import {
  checkDeviceAuthorization,
  DEVICE_LATEST_KEY,
  DEVICE_PHOTO_PREFIX,
  devicePhotoStore,
  isDevicePhotoId,
  readBounded,
  type LatestDevicePhoto,
} from "@/lib/device-photo-server";

const NO_STORE = { "Cache-Control": "no-store" };

export async function GET(
  request: Request,
  { params }: { params: Promise<{ id: string }> },
) {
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

  const { id } = await params;
  if (!isDevicePhotoId(id)) {
    return new Response("Invalid photo id.", {
      status: 400,
      headers: NO_STORE,
    });
  }

  try {
    const store = devicePhotoStore();
    const photoKey = `${DEVICE_PHOTO_PREFIX}${id}`;
    const photo = (await readBounded(
      store.get(photoKey, {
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

    const etag = `"${id}"`;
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
    console.error("Failed to read device photo:", error);
    return new Response("Could not load the photo.", {
      status: 503,
      headers: NO_STORE,
    });
  }
}

export async function DELETE(
  request: Request,
  { params }: { params: Promise<{ id: string }> },
) {
  const authorization = checkDeviceAuthorization(request, "upload");
  if (authorization === "unconfigured") {
    return Response.json(
      { error: "Photo uploads are not configured." },
      { status: 503, headers: NO_STORE },
    );
  }
  if (authorization === "unauthorized") {
    return Response.json(
      { error: "Unauthorized." },
      { status: 401, headers: NO_STORE },
    );
  }

  const { id } = await params;
  if (!isDevicePhotoId(id)) {
    return Response.json(
      { error: "Invalid photo id." },
      { status: 400, headers: NO_STORE },
    );
  }

  try {
    const store = devicePhotoStore();
    const photoKey = `${DEVICE_PHOTO_PREFIX}${id}`;
    const photo = await readBounded(
      store.getMetadata(photoKey, { consistency: "strong" }),
    );
    if (!photo) {
      return Response.json(
        { error: "Photo not found." },
        { status: 404, headers: NO_STORE },
      );
    }

    await store.delete(photoKey);
    const latest = await readBounded(
      store.getWithMetadata(DEVICE_LATEST_KEY, {
        consistency: "strong",
        type: "json",
      }),
    );
    const latestPhoto = latest?.data as Partial<LatestDevicePhoto> | undefined;

    if (latestPhoto?.id === id && latest?.etag) {
      const { blobs } = await store.list({ prefix: DEVICE_PHOTO_PREFIX });
      const previous = blobs
        .filter(
          (blob) =>
            blob.key !== photoKey && blob.key.startsWith(DEVICE_PHOTO_PREFIX),
        )
        .sort((left, right) => right.key.localeCompare(left.key))[0];

      if (previous) {
        const previousEntry = await store.getWithMetadata(previous.key, {
          consistency: "strong",
          type: "arrayBuffer",
        });
        const previousId = previous.key.slice(DEVICE_PHOTO_PREFIX.length);
        if (previousEntry && isDevicePhotoId(previousId)) {
          const metadata = previousEntry.metadata ?? {};
          const createdAt =
            typeof metadata.createdAt === "string"
              ? metadata.createdAt
              : new Date(Number(previousId.slice(0, 13))).toISOString();
          await store.setJSON(
            DEVICE_LATEST_KEY,
            { id: previousId, createdAt } satisfies LatestDevicePhoto,
            { onlyIfMatch: latest.etag },
          );
        }
      } else {
        await store.setJSON(
          DEVICE_LATEST_KEY,
          { id: "", createdAt: "" } satisfies LatestDevicePhoto,
          { onlyIfMatch: latest.etag },
        );
      }
    }

    return Response.json({ ok: true }, { headers: NO_STORE });
  } catch (error) {
    console.error("Failed to delete device photo:", error);
    return Response.json(
      { error: "Could not delete the photo." },
      { status: 503, headers: NO_STORE },
    );
  }
}
