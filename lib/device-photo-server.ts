import { createHash, timingSafeEqual } from "node:crypto";
import { getStore } from "@netlify/blobs";

export const MAX_DEVICE_PHOTO_BYTES = 40_000;
export const DEVICE_PHOTO_WIDTH = 128;
export const DEVICE_PHOTO_HEIGHT = 160;
export const DEVICE_PHOTO_PREFIX = "photos/";
export const DEVICE_LATEST_KEY = "meta/latest";

export interface LatestDevicePhoto {
  id: string;
  createdAt: string;
}

interface StoredEntry {
  data: unknown;
  etag?: string;
  metadata?: Record<string, unknown>;
}

interface BlobEntry {
  key: string;
  metadata?: Record<string, unknown>;
}

interface Storage {
  get: (
    key: string,
    opts?: { consistency?: string; type?: "json" | "arrayBuffer" },
  ) => Promise<unknown | null>;
  set: (
    key: string,
    value: ArrayBuffer,
    opts?: { metadata?: Record<string, unknown> },
  ) => Promise<void>;
  getMetadata: (
    key: string,
    opts?: { consistency?: string },
  ) => Promise<{ exists: boolean; metadata?: Record<string, unknown> } | null>;
  delete: (key: string) => Promise<void>;
  getWithMetadata: (
    key: string,
    opts?: { consistency?: string; type?: "json" | "arrayBuffer" },
  ) => Promise<{ data: unknown; etag?: string; metadata?: Record<string, unknown> } | null>;
  setJSON: (
    key: string,
    value: unknown,
    opts?: { onlyIfMatch?: string; onlyIfNew?: boolean },
  ) => Promise<{ modified: boolean }>;
  list: (opts?: { prefix?: string }) => Promise<{ blobs: BlobEntry[] }>;
}

// In-memory fallback is only for local development; production needs durable
// Netlify Blobs storage across serverless invocations.
function createLocalStore(): Storage {
  const store = new Map<string, StoredEntry>();
  let etagCounter = 0;

  const nowIso = () => new Date().toISOString();

  return {
    async get(key, opts) {
      const entry = store.get(key);
      if (!entry) return null;
      const type = opts?.type ?? "json";
      if (type === "arrayBuffer") {
        const buf = entry.data as ArrayBuffer;
        return buf ? buf.slice(0) : null;
      }
      return entry.data ?? null;
    },
    async set(key, value, opts) {
      store.set(key, {
        data: value.slice(0),
        metadata: opts?.metadata,
      });
    },
    async getMetadata(key, opts) {
      const entry = store.get(key);
      if (!entry) return null;
      return { exists: true, metadata: entry.metadata };
    },
    async delete(key) {
      store.delete(key);
    },
    async getWithMetadata(key, opts) {
      const entry = store.get(key);
      if (!entry) return null;
      const type = opts?.type ?? "json";
      const data = type === "arrayBuffer"
        ? (entry.data as ArrayBuffer).slice(0)
        : entry.data;
      return { data, etag: entry.etag, metadata: entry.metadata };
    },
    async setJSON(key, value, opts) {
      const current = store.get(key);
      if (opts?.onlyIfMatch && current?.etag !== opts.onlyIfMatch) {
        return { modified: false };
      }
      if (opts?.onlyIfNew && current) {
        return { modified: false };
      }
      const etag = String(++etagCounter);
      store.set(key, { data: value, etag });
      return { modified: true };
    },
    async list(opts) {
      const prefix = opts?.prefix ?? "";
      const blobs: BlobEntry[] = [];
      for (const [key, entry] of store) {
        if (key.startsWith(prefix)) {
          blobs.push({ key, metadata: entry.metadata });
        }
      }
      blobs.sort((a, b) => b.key.localeCompare(a.key));
      return { blobs };
    },
  };
}

let netlifyStore: Storage | null = null;
let localStore: Storage | null = null;

export const devicePhotoStore = (): Storage => {
  if (netlifyStore) return netlifyStore;
  if (localStore) return localStore;

  // Try Netlify Blobs; fall back to in-memory store when not configured
  // (e.g. local development without NETLIFY_BLOBS_SITE_ID / token).
  try {
    const blobStore = getStore({ name: "device", consistency: "strong" });
    netlifyStore = blobStore as unknown as Storage;
    return netlifyStore;
  } catch (error) {
    if (process.env.NODE_ENV === "production") throw error;
    localStore = createLocalStore();
    return localStore;
  }
};

export function constantTimeEqual(left: string, right: string) {
  const leftHash = createHash("sha256").update(left).digest();
  const rightHash = createHash("sha256").update(right).digest();
  return timingSafeEqual(leftHash, rightHash);
}

export function checkDeviceAuthorization(
  request: Request,
  kind: "device" | "upload",
): "authorized" | "unauthorized" | "unconfigured" {
  const secretName = kind === "device" ? "DEVICE_TOKEN" : "UPLOAD_SECRET";
  const expected = process.env[secretName];
  if (!expected) return "unconfigured";

  const authorization =
    kind === "device"
      ? request.headers.get("authorization") ?? ""
      : request.headers.get("x-upload-secret") ?? "";
  const supplied =
    kind === "device"
      ? authorization.match(/^Bearer\s+(.+)$/i)?.[1] ?? ""
      : authorization;

  return constantTimeEqual(supplied, expected)
    ? "authorized"
    : "unauthorized";
}

export function isBaselineDeviceJpeg(bytes: Uint8Array) {
  if (
    bytes.length < 4 ||
    bytes[0] !== 0xff ||
    bytes[1] !== 0xd8 ||
    bytes[bytes.length - 2] !== 0xff ||
    bytes[bytes.length - 1] !== 0xd9
  ) {
    return false;
  }

  const baselineSof = 0xc0;
  const sofMarkers = new Set([
    0xc0, 0xc1, 0xc2, 0xc3, 0xc5, 0xc6, 0xc7, 0xc9, 0xca, 0xcb, 0xcd, 0xce,
    0xcf,
  ]);
  let offset = 2;

  while (offset < bytes.length) {
    if (bytes[offset] !== 0xff) return false;
    while (bytes[offset] === 0xff) offset += 1;
    if (offset >= bytes.length) return false;

    const marker = bytes[offset];
    offset += 1;
    if (marker === 0xd9 || marker === 0xda) break;
    if (marker === 0x01 || (marker >= 0xd0 && marker <= 0xd7)) continue;

    if (offset + 2 > bytes.length) return false;
    const segmentLength = (bytes[offset] << 8) | bytes[offset + 1];
    if (segmentLength < 2 || offset + segmentLength > bytes.length) {
      return false;
    }

    if (sofMarkers.has(marker)) {
      if (marker !== baselineSof || segmentLength < 8) return false;
      if (bytes[offset + 2] !== 8) return false;
      const height = (bytes[offset + 3] << 8) | bytes[offset + 4];
      const width = (bytes[offset + 5] << 8) | bytes[offset + 6];
      return width === DEVICE_PHOTO_WIDTH && height === DEVICE_PHOTO_HEIGHT;
    }

    offset += segmentLength;
  }

  return false;
}

export async function readBoundedUpload(request: Request) {
  const declaredLength = Number(request.headers.get("content-length"));
  if (
    Number.isFinite(declaredLength) &&
    declaredLength > MAX_DEVICE_PHOTO_BYTES
  ) {
    return { tooLarge: true as const };
  }

  const reader = request.body?.getReader();
  if (!reader) return { tooLarge: false as const, bytes: new Uint8Array() };

  const chunks: Uint8Array[] = [];
  let length = 0;
  try {
    while (true) {
      const { done, value } = await reader.read();
      if (done) break;
      length += value.byteLength;
      if (length > MAX_DEVICE_PHOTO_BYTES) {
        await reader.cancel();
        return { tooLarge: true as const };
      }
      chunks.push(value);
    }
  } finally {
    reader.releaseLock();
  }

  const bytes = new Uint8Array(length);
  let offset = 0;
  for (const chunk of chunks) {
    bytes.set(chunk, offset);
    offset += chunk.byteLength;
  }

  return { tooLarge: false as const, bytes };
}

// A strong-consistency read of a key that does not exist stalls for ~30s on
// the Netlify edge (the SDK retries 5×5s on the resulting 5xx) before the
// function times out, so every read of a possibly-missing key goes through
// this guard. On timeout the read resolves to `null`, which callers already
// handle; correctness comes from the conditional writes, not the read.
const READ_TIMEOUT_MS = 5_000;

export async function readBounded<T>(
  read: Promise<T | null>,
): Promise<T | null> {
  let timer: ReturnType<typeof setTimeout> | undefined;
  const timeout = new Promise<null>((resolve) => {
    timer = setTimeout(() => resolve(null), READ_TIMEOUT_MS);
  });
  // The abandoned request keeps retrying in the background; swallow its
  // eventual rejection so it never surfaces as an unhandled rejection.
  read.catch(() => undefined);
  try {
    return await Promise.race([read, timeout]);
  } finally {
    if (timer !== undefined) clearTimeout(timer);
  }
}

export async function updateLatestIfNewer(
  store: Storage,
  candidate: LatestDevicePhoto,
) {
  for (let attempt = 0; attempt < 5; attempt += 1) {
    const current = await readBounded(
      store.getWithMetadata(DEVICE_LATEST_KEY, {
        consistency: "strong",
        type: "json",
      }),
    );

    if (current) {
      const currentPhoto = current.data as Partial<LatestDevicePhoto>;
      if (
        typeof currentPhoto.id === "string" &&
        currentPhoto.id >= candidate.id
      ) {
        return;
      }

      const result = await store.setJSON(DEVICE_LATEST_KEY, candidate, {
        onlyIfMatch: current.etag,
      });
      if (result.modified) return;
    } else {
      const result = await store.setJSON(DEVICE_LATEST_KEY, candidate, {
        onlyIfNew: true,
      });
      if (result.modified) return;
    }
  }

  throw new Error("Could not update the latest device photo after retries.");
}

export function isDevicePhotoId(value: string) {
  return /^\d{13}-[0-9a-f]{8}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{12}$/i.test(
    value,
  );
}
