import { getCloudinaryConfig } from "@/lib/cloudinary-server";
import {
  checkDeviceAuthorization,
  DEVICE_PHOTO_PREFIX,
  devicePhotoStore,
  isDevicePhotoId,
  readBounded,
} from "@/lib/device-photo-server";

const NO_STORE = { "Cache-Control": "private, no-store" };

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

  // Redirect to Cloudinary directly — avoid Netlify function timeouts.
  // Use q_85 (not q_auto) so Cloudinary delivers baseline sequential JPEG
  // (SOF0), which TJpgDec on the ESP32 can decode.
  const cloudName =
    getCloudinaryConfig()?.cloudName ??
    process.env.NEXT_PUBLIC_CLOUDINARY_CLOUD_NAME ??
    "tbqsgij4";
  const encodedPublicId = publicId
    .split("/")
    .map(encodeURIComponent)
    .join("/");
  const cloudinaryUrl = `https://res.cloudinary.com/${cloudName}/image/upload/w_128,h_160,c_fill,f_jpg,q_85/${encodedPublicId}.jpg`;

  return new Response(null, {
    status: 302,
    headers: {
      ...NO_STORE,
      "Location": cloudinaryUrl,
    },
  });
}
