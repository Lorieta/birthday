import { getCloudinaryConfig } from "@/lib/cloudinary-server";
import sharp from "sharp";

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
  // so_ = start offset (seek to time), w/h/c_fill for crop+resize.
  // The response is re-encoded as baseline JPEG on the server because
  // TJpgDec on the ESP32 only supports baseline sequential JPEG.
  const transform = `so_${time.toFixed(2)},w_128,h_160,c_fill,f_jpg,q_auto:best`;
  const cloudinaryUrl = `https://res.cloudinary.com/${cfg.cloudName}/video/upload/${transform}/${encodedId}.jpg`;

  try {
    const upstream = await fetch(cloudinaryUrl, {
      headers: { Accept: "image/jpeg" },
      signal: AbortSignal.timeout(15_000),
    });

    if (!upstream.ok) {
      const status = upstream.status === 404 ? 404 : 502;
      return new Response(
        status === 404 ? "Video not found." : "Could not extract frame.",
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
    console.error("Failed to extract video frame:", error);
    return new Response("Could not extract frame.", {
      status: 504,
      headers: NO_STORE,
    });
  }
}
