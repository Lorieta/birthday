import { getCloudinaryConfig } from "@/lib/cloudinary-server";
import sharp from "sharp";
import {
  DEVICE_PHOTO_PREFIX,
  devicePhotoStore,
  isDevicePhotoId,
  readBounded,
} from "@/lib/device-photo-server";

const NO_STORE = { "Cache-Control": "private, no-store" };

export async function GET(request: Request) {
  const auth = request.headers.get("authorization");
  const expected = process.env.DEVICE_TOKEN;
  if (!expected || auth !== `Bearer ${expected}`) {
    return new Response("Unauthorized.", { status: 401, headers: NO_STORE });
  }

  const url = new URL(request.url);
  const publicId = url.searchParams.get("publicId");
  if (!publicId || publicId.length > 255) {
    return new Response("Missing or invalid publicId.", {
      status: 400,
      headers: NO_STORE,
    });
  }

  // Photos that live in the device store are already baseline 128×160 JPEGs,
  // so serve them directly instead of proxying Cloudinary.
  if (isDevicePhotoId(publicId)) {
    try {
      const store = devicePhotoStore();
      const photo = (await readBounded(
        store.get(`${DEVICE_PHOTO_PREFIX}${publicId}`, {
          consistency: "strong",
          type: "arrayBuffer",
        }),
      )) as ArrayBuffer | null;

      if (photo === null) {
        return new Response("Photo not found.", {
          status: 404,
          headers: NO_STORE,
        });
      }

      return new Response(photo, {
        status: 200,
        headers: {
          ...NO_STORE,
          "Content-Type": "image/jpeg",
          "Content-Length": String(photo.byteLength),
          "X-Content-Type-Options": "nosniff",
        },
      });
    } catch (error) {
      console.error("Failed to read device-store photo:", error);
      return new Response("Could not fetch photo.", {
        status: 503,
        headers: NO_STORE,
      });
    }
  }

  const cfg = getCloudinaryConfig();
  if (!cfg) {
    return new Response("Cloudinary is not configured.", {
      status: 503,
      headers: NO_STORE,
    });
  }

  // Build a Cloudinary URL that resizes to 128x160 and converts to JPEG.
  // The response is re-encoded as baseline JPEG on the server (see below)
  // because TJpgDec on the ESP32 only supports baseline sequential JPEG,
  // while Cloudinary may deliver progressive JPEG by default.
  const encodedId = publicId
    .split("/")
    .map(encodeURIComponent)
    .join("/");
  const transform = "w_128,h_160,c_fill,f_jpg,q_auto:best";
  const cloudinaryUrl = `https://res.cloudinary.com/${cfg.cloudName}/image/upload/${transform}/${encodedId}.jpg`;

  try {
    const upstream = await fetch(cloudinaryUrl, {
      headers: { Accept: "image/jpeg" },
      signal: AbortSignal.timeout(15_000),
    });

    if (!upstream.ok) {
      const status = upstream.status === 404 ? 404 : 502;
      return new Response(
        status === 404 ? "Photo not found." : "Could not fetch photo.",
        { status, headers: NO_STORE },
      );
    }

    const body = await upstream.arrayBuffer();

    // Re-encode as baseline JPEG: Cloudinary may deliver progressive JPEG,
    // but TJpgDec on the ESP32 only supports baseline sequential JPEG.
    const baseline = await sharp(body)
      .jpeg({ progressive: false })
      .toBuffer();

    return new Response(baseline, {
      status: 200,
      headers: {
        ...NO_STORE,
        "Content-Type": "image/jpeg",
        "Content-Length": String(baseline.length),
        "X-Content-Type-Options": "nosniff",
      },
    });
  } catch (error) {
    console.error("Failed to proxy device photo:", error);
    return new Response("Could not fetch photo.", {
      status: 504,
      headers: NO_STORE,
    });
  }
}
