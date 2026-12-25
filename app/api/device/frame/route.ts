import { getCloudinaryConfig } from "@/lib/cloudinary-server";
import { checkDeviceAuthorization } from "@/lib/device-photo-server";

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
  const timeParam = url.searchParams.get("t");

  if (!publicId || publicId.length > 255) {
    return new Response("Missing or invalid publicId.", {
      status: 400,
      headers: NO_STORE,
    });
  }

  const time = timeParam !== null ? Number(timeParam) : 0;
  if (!Number.isFinite(time) || time < 0 || time > 3600) {
    return new Response("Invalid time parameter.", {
      status: 400,
      headers: NO_STORE,
    });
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
  const transform = `so_${time.toFixed(2)},w_128,h_160,c_fill,f_jpg,q_85`;
  const cloudinaryUrl = `https://res.cloudinary.com/${cloudName}/video/upload/${transform}/${encodedPublicId}.jpg`;

  return new Response(null, {
    status: 302,
    headers: {
      ...NO_STORE,
      "Location": cloudinaryUrl,
    },
  });
}
