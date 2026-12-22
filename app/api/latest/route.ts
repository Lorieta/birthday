import {
  checkDeviceAuthorization,
  DEVICE_LATEST_KEY,
  DEVICE_PHOTO_PREFIX,
  devicePhotoStore,
  isDevicePhotoId,
  readBounded,
} from "@/lib/device-photo-server";

const NO_STORE = { "Cache-Control": "no-store" };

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

  try {
    const store = devicePhotoStore();
    const latestEntry = await readBounded(
      store.get(DEVICE_LATEST_KEY, {
        consistency: "strong",
        type: "json",
      }),
    );
    const latest = latestEntry as { id?: unknown } | null;
    if (typeof latest?.id !== "string" || !isDevicePhotoId(latest.id)) {
      return new Response("No photo available.", {
        status: 404,
        headers: NO_STORE,
      });
    }

    const etag = `"${latest.id}"`;
    const ifNoneMatch = request.headers.get("if-none-match");
    const matchingTags = ifNoneMatch?.split(",").map((tag) => tag.trim()) ?? [];
    if (
      matchingTags.includes("*") ||
      matchingTags.some((tag) => tag.replace(/^W\//, "") === etag)
    ) {
      return new Response(null, {
        status: 304,
        headers: { ...NO_STORE, ETag: etag },
      });
    }

    const photo = (await readBounded(
      store.get(`${DEVICE_PHOTO_PREFIX}${latest.id}`, {
        consistency: "strong",
        type: "arrayBuffer",
      }),
    )) as ArrayBuffer | null;
    if (photo === null) {
      return new Response("No photo available.", {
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
        ETag: etag,
        "X-Content-Type-Options": "nosniff",
      },
    });
  } catch (error) {
    console.error("Failed to read latest device photo:", error);
    return new Response("Could not load the latest photo.", {
      status: 503,
      headers: NO_STORE,
    });
  }
}
