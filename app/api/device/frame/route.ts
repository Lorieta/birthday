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

  // Redirect to Cloudinary directly — avoid Netlify function timeouts
  // For small 128×160 frames Cloudinary delivers baseline sequential JPEG,
  // which TJpgDec on the ESP32 can decode.
  const transform = `so_${time.toFixed(2)},w_128,h_160,c_fill,f_jpg,q_auto:best`;
  const cloudinaryUrl = `https://res.cloudinary.com/tbqsgij4/video/upload/${transform}/${encodeURIComponent(publicId)}.jpg`;

  return new Response(null, {
    status: 302,
    headers: {
      ...NO_STORE,
      "Location": cloudinaryUrl,
    },
  });
}
