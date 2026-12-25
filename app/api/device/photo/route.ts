import { getCloudinaryConfig } from "@/lib/cloudinary-server";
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

  // Build a Cloudinary URL that resizes to 128x160 and delivers baseline JPEG.
  // Redirect the client (ESP32) directly to Cloudinary instead of proxying
  // through this serverless function — avoids Netlify function timeouts.
  // For small 128×160 images Cloudinary delivers baseline sequential JPEG,
  // which TJpgDec on the ESP32 can decode.
  const encodedId = publicId
    .split("/")
    .map(encodeURIComponent)
    .join("/");
  const transform = "w_128,h_160,c_fill,f_jpg,q_auto:best";
  const cloudinaryUrl = `https://res.cloudinary.com/${cfg.cloudName}/image/upload/${transform}/${encodedId}.jpg`;

  return new Response(null, {
    status: 302,
    headers: {
      ...NO_STORE,
      "Location": cloudinaryUrl,
    },
  });
}
