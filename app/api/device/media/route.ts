import { v2 as cloudinary } from "cloudinary";
import { getCloudinaryConfig } from "@/lib/cloudinary-server";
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

function titleFromResource(r: CloudinaryResource, type: "photo" | "video") {
  const label = type === "video" ? "Video" : "Photo";
  if (r.created_at) {
    const d = new Date(r.created_at);
    if (!Number.isNaN(d.getTime())) {
      const pad = (n: number) => String(n).padStart(2, "0");
      return `${label} ${pad(d.getMonth() + 1)}/${pad(d.getDate())} ${pad(d.getHours())}:${pad(d.getMinutes())}`;
    }
  }
  return label;
}

// The Admin API list response omits duration, so read it from the video
// file header (see lib/video-duration.ts). Cached there for 30 minutes.

export async function GET(request: Request) {
  const auth = request.headers.get("authorization");
  const expected = process.env.DEVICE_TOKEN;
  if (!expected || auth !== `Bearer ${expected}`) {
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
    const [images, videos] = await Promise.all([
      listResources("image"),
      listResources("video"),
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
