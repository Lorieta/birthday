import { v2 as cloudinary } from "cloudinary";
import { getCloudinaryConfig } from "@/lib/cloudinary-server";
import {
  checkDeviceAuthorization,
  DEVICE_PHOTO_PREFIX,
  devicePhotoStore,
  isDevicePhotoId,
} from "@/lib/device-photo-server";
import { fetchVideoDuration } from "@/lib/video-duration";

const NO_STORE = { "Cache-Control": "private, no-store" };
const MEDIA_PREFIX = "scrapbook";
const MAX_RESULTS = 500;
const MAX_PAGES = 5;

interface CloudinaryResource {
  resource_type: string;
  public_id: string;
  secure_url: string;
  width?: number;
  height?: number;
  duration?: number;
  original_filename?: string;
  created_at?: string;
}

interface DeviceMediaItem {
  id: string;
  type: "photo" | "video";
  title: string;
  duration?: number;
}

async function listResources(resourceType: "image" | "video") {
  const resources: CloudinaryResource[] = [];
  let nextCursor: string | undefined;

  for (let page = 0; page < MAX_PAGES; page += 1) {
    const result = (await cloudinary.api.resources({
      type: "upload",
      resource_type: resourceType,
      prefix: MEDIA_PREFIX,
      max_results: MAX_RESULTS,
      ...(nextCursor ? { next_cursor: nextCursor } : {}),
    })) as { resources?: CloudinaryResource[]; next_cursor?: string };

    for (const resource of result.resources ?? []) {
      if (
        resource &&
        typeof resource.public_id === "string" &&
        typeof resource.secure_url === "string"
      ) {
        resources.push(resource);
      }
    }

    nextCursor = result.next_cursor;
    if (!nextCursor) break;
  }

  return resources;
}

function titleFromCreatedAt(iso: string | undefined, type: "photo" | "video") {
  const label = type === "video" ? "Video" : "Photo";
  if (iso) {
    const d = new Date(iso);
    if (!Number.isNaN(d.getTime())) {
      const pad = (n: number) => String(n).padStart(2, "0");
      return `${label} ${pad(d.getMonth() + 1)}/${pad(d.getDate())} ${pad(d.getHours())}:${pad(d.getMinutes())}`;
    }
  }
  return label;
}

function titleFromResource(r: CloudinaryResource, type: "photo" | "video") {
  return titleFromCreatedAt(r.created_at, type);
}

// Photos that only exist in the Netlify Blobs device store (not yet copied to
// Cloudinary) are listed too, so the pin can show them. Any device-store photo
// whose id matches a Cloudinary public_id (the `scrapbook/` prefix is stripped
// for comparison) is skipped so the same photo isn't listed twice.
async function listDevicePhotos(
  cloudinaryPhotoIds: Set<string> = new Set(),
): Promise<DeviceMediaItem[]> {
  try {
    const store = devicePhotoStore();
    const { blobs } = await store.list({ prefix: DEVICE_PHOTO_PREFIX });

    return blobs
      .map((blob) => ({
        id: blob.key.slice(DEVICE_PHOTO_PREFIX.length),
        metadata: blob.metadata ?? {},
      }))
      .filter(
        ({ id, metadata }) =>
          isDevicePhotoId(id) &&
          // Skip device-store photos already published to Cloudinary.
          !cloudinaryPhotoIds.has(id) &&
          typeof metadata.cloudinaryPublicId !== "string",
      )
      .map(({ id, metadata }) => ({
        id,
        type: "photo" as const,
        title: titleFromCreatedAt(
          typeof metadata.createdAt === "string"
            ? metadata.createdAt
            : new Date(Number(id.slice(0, 13))).toISOString(),
          "photo",
        ),
      }));
  } catch (error) {
    // The device store is optional here: Cloudinary media still works without
    // it, so a store outage must not break the whole media list.
    console.error("Failed to list device-store photos:", error);
    return [];
  }
}

// The Admin API list response omits duration, so read it from the video
// file header (see lib/video-duration.ts). Cached there for 30 minutes.

export async function GET(request: Request) {
  const authorization = checkDeviceAuthorization(request, "device");
  if (authorization === "unconfigured") {
    return new Response("Device access is not configured.", {
      status: 503,
      headers: NO_STORE,
    });
  }
  if (authorization === "unauthorized") {
    return new Response("Unauthorized.", { status: 401, headers: NO_STORE });
  }

  const cfg = getCloudinaryConfig();
  if (!cfg) {
    return new Response("Cloudinary is not configured.", {
      status: 503,
      headers: NO_STORE,
    });
  }

  cloudinary.config({
    cloud_name: cfg.cloudName,
    api_key: cfg.apiKey,
    api_secret: cfg.apiSecret,
  });

  try {
    const images = await listResources("image");
    const cloudinaryPhotoIds = new Set(
      images.map((r) => r.public_id.replace(/^scrapbook\//, "")),
    );
    const [videos, devicePhotos] = await Promise.all([
      listResources("video"),
      listDevicePhotos(cloudinaryPhotoIds),
    ]);

    const videoDurations = await Promise.all(
      videos.map((r) => fetchVideoDuration(cfg.cloudName, r.public_id)),
    );

    const items: DeviceMediaItem[] = [
      ...images.map((r) => ({
        id: r.public_id,
        type: "photo" as const,
        title: titleFromResource(r, "photo"),
      })),
      ...videos.map((r, i) => ({
        id: r.public_id,
        type: "video" as const,
        title: titleFromResource(r, "video"),
        duration: videoDurations[i],
      })),
      ...devicePhotos,
    ].sort((a, b) => a.title.localeCompare(b.title));

    return new Response(JSON.stringify({ items }), {
      status: 200,
      headers: { ...NO_STORE, "Content-Type": "application/json" },
    });
  } catch (error) {
    console.error("Failed to list device media:", error);
    return new Response("Could not list media.", {
      status: 503,
      headers: NO_STORE,
    });
  }
}
