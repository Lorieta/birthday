import { randomUUID } from "node:crypto";
import {
  checkDeviceAuthorization,
  DEVICE_PHOTO_PREFIX,
  devicePhotoStore,
  isBaselineDeviceJpeg,
  MAX_DEVICE_PHOTO_BYTES,
  readBoundedUpload,
  updateLatestIfNewer,
} from "@/lib/device-photo-server";

const NO_STORE = { "Cache-Control": "no-store" };

export async function POST(request: Request) {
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

  if (request.headers.get("content-type")?.split(";")[0].trim() !== "image/jpeg") {
    return Response.json(
      { error: "Upload must be a JPEG image." },
      { status: 415, headers: NO_STORE },
    );
  }

  let upload: Awaited<ReturnType<typeof readBoundedUpload>>;
  try {
    upload = await readBoundedUpload(request);
  } catch (error) {
    console.error("Failed to read device photo upload:", error);
    return Response.json(
      { error: "Could not read the uploaded photo." },
      { status: 400, headers: NO_STORE },
    );
  }

  if (upload.tooLarge) {
    return Response.json(
      { error: `Photo must be ${MAX_DEVICE_PHOTO_BYTES} bytes or smaller.` },
      { status: 413, headers: NO_STORE },
    );
  }
  if (!isBaselineDeviceJpeg(upload.bytes)) {
    return Response.json(
      { error: "Photo must be a baseline 128×160 JPEG." },
      { status: 400, headers: NO_STORE },
    );
  }

  const now = Date.now();
  const createdAt = new Date(now).toISOString();
  const id = `${now.toString().padStart(13, "0")}-${randomUUID()}`;

  try {
    const store = devicePhotoStore();
    const body = new ArrayBuffer(upload.bytes.byteLength);
    new Uint8Array(body).set(upload.bytes);
    await store.set(`${DEVICE_PHOTO_PREFIX}${id}`, body, {
      metadata: { createdAt },
    });
    await updateLatestIfNewer(store, { id, createdAt });
    return Response.json({ id }, { status: 201, headers: NO_STORE });
  } catch (error) {
    console.error("Failed to store device photo:", error);
    return Response.json(
      { error: "Could not store the uploaded photo." },
      { status: 503, headers: NO_STORE },
    );
  }
}
