import { getCloudinaryConfig } from "@/lib/cloudinary-server";

const NO_STORE = { "Cache-Control": "private, no-store" };

export async function GET(request: Request) {
  const auth = request.headers.get("authorization");
  const expected = process.env.DEVICE_TOKEN;
  if (!expected || auth !== `Bearer ${expected}`) {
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

  const cfg = getCloudinaryConfig();
  if (!cfg) {
    return new Response("Cloudinary is not configured.", {
      status: 503,
      headers: NO_STORE,
    });
  }

  const encodedId = publicId
    .split("/")
    .map(encodeURIComponent)
    .join("/");

  // Extract a frame at `time` seconds, resize to 128x160, output as JPEG.
  // Redirect the client (ESP32) directly to Cloudinary instead of proxying
  // through this serverless function — avoids Netlify function timeouts.
  // For small 128×160 frames Cloudinary delivers baseline sequential JPEG,
  // which TJpgDec on the ESP32 can decode.
  const transform = `so_${time.toFixed(2)},w_128,h_160,c_fill,f_jpg,q_auto:best`;
  const cloudinaryUrl = `https://res.cloudinary.com/${cfg.cloudName}/video/upload/${transform}/${encodedId}.jpg`;

  return new Response(null, {
    status: 302,
    headers: {
      ...NO_STORE,
      "Location": cloudinaryUrl,
    },
  });
}
