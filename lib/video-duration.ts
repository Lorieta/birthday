/**
 * Extracts video duration from a Cloudinary-hosted video by reading the
 * ISO BMFF (MP4/MOV) `mvhd` box via HTTP range requests — the Admin API
 * does not return `duration` for these assets.
 */

const cache = new Map<string, { duration?: number; expires: number }>();
const TTL_MS = 30 * 60 * 1000;
const WINDOW = 512 * 1024; // bytes to fetch from each end of the file
const MAX_FULL_READ = 4 * 1024 * 1024;

function encodePath(publicId: string) {
  return publicId.split("/").map(encodeURIComponent).join("/");
}

function plausibilityOk(seconds: number) {
  return seconds >= 0.1 && seconds <= 6 * 3600;
}

/** Scans an ISO BMFF buffer for a valid mvhd box and returns seconds. */
function findDuration(buf: Buffer): number | undefined {
  const marker = Buffer.from("mvhd");
  let idx = buf.indexOf(marker);
  while (idx !== -1) {
    if (idx >= 4 && idx + 24 <= buf.length) {
      const boxSize = buf.readUInt32BE(idx - 4);
      const version = buf.readUInt8(idx + 4);
      if (version === 0 && boxSize >= 24 && boxSize < 1024 * 1024) {
        const timescale = buf.readUInt32BE(idx + 16);
        const duration = buf.readUInt32BE(idx + 20);
        if (timescale >= 1 && timescale <= 1_000_000 && duration > 0) {
          const seconds = duration / timescale;
          if (plausibilityOk(seconds)) return seconds;
        }
      } else if (
        version === 1 &&
        boxSize >= 32 &&
        boxSize < 1024 * 1024 &&
        idx + 36 <= buf.length
      ) {
        const timescale = buf.readUInt32BE(idx + 24);
        const duration = Number(buf.readBigUInt64BE(idx + 28));
        if (timescale >= 1 && timescale <= 1_000_000 && duration > 0) {
          const seconds = duration / timescale;
          if (plausibilityOk(seconds)) return seconds;
        }
      }
    }
    idx = buf.indexOf(marker, idx + 1);
  }
  return undefined;
}

async function fetchRange(
  url: string,
  start: number,
  end: number,
): Promise<Buffer | null> {
  try {
    const res = await fetch(url, {
      headers: { Range: `bytes=${start}-${end}` },
      signal: AbortSignal.timeout(20_000),
    });
    if (res.status === 206) {
      return Buffer.from(await res.arrayBuffer());
    }
    // Range not honored — only read the body if it is small
    const len = Number(res.headers.get("content-length"));
    if (res.status === 200 && Number.isFinite(len) && len <= MAX_FULL_READ) {
      return Buffer.from(await res.arrayBuffer());
    }
    await res.body?.cancel();
    return null;
  } catch {
    return null;
  }
}

export async function fetchVideoDuration(
  cloudName: string,
  publicId: string,
): Promise<number | undefined> {
  const key = `${cloudName}/${publicId}`;
  const hit = cache.get(key);
  if (hit && hit.expires > Date.now()) return hit.duration;

  const url = `https://res.cloudinary.com/${cloudName}/video/upload/${encodePath(publicId)}`;
  let duration: number | undefined;

  try {
    const head = await fetch(url, {
      method: "HEAD",
      signal: AbortSignal.timeout(15_000),
    });
    const size = Number(head.headers.get("content-length"));
    await head.body?.cancel();

    if (Number.isFinite(size) && size > 0) {
      if (size <= WINDOW) {
        const all = await fetchRange(url, 0, size - 1);
        duration = all ? findDuration(all) : undefined;
      } else {
        // moov (and mvhd) sits at the start or end of the file
        const tail = await fetchRange(url, size - WINDOW, size - 1);
        duration = tail ? findDuration(tail) : undefined;
        if (!duration) {
          const front = await fetchRange(url, 0, WINDOW - 1);
          duration = front ? findDuration(front) : undefined;
        }
      }
    }
  } catch {
    // leave duration undefined; caller falls back to a default
  }

  cache.set(key, { duration, expires: Date.now() + TTL_MS });
  return duration;
}
