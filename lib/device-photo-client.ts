import type { NewMemory } from "@/lib/scrapbook-types";

const UPLOAD_SECRET_KEY = "birthday-device-upload-secret";
const PENDING_PHOTO_KEY = "birthday-device-pending-photo";
const MAX_PHOTO_BYTES = 40_000;

function loadImage(src: string) {
  return new Promise<HTMLImageElement>((resolve, reject) => {
    const image = new Image();
    image.crossOrigin = "anonymous";
    image.onload = () => resolve(image);
    image.onerror = () => reject(new Error("Could not load the selected photo."));
    image.src = src;
  });
}

function canvasBlob(canvas: HTMLCanvasElement, quality: number) {
  return new Promise<Blob>((resolve, reject) => {
    canvas.toBlob(
      (blob) => {
        if (blob) resolve(blob);
        else reject(new Error("Could not encode the pin photo."));
      },
      "image/jpeg",
      quality,
    );
  });
}

async function createPinPhoto(memory: Pick<NewMemory, "media" | "date">) {
  const image = await loadImage(memory.media.src);
  const canvas = document.createElement("canvas");
  canvas.width = 128;
  canvas.height = 160;

  const context = canvas.getContext("2d");
  if (!context) throw new Error("Canvas is not available in this browser.");

  context.fillStyle = "#ffffff";
  context.fillRect(0, 0, canvas.width, canvas.height);

  const side = Math.min(image.naturalWidth, image.naturalHeight);
  const sourceX = (image.naturalWidth - side) / 2;
  const sourceY = (image.naturalHeight - side) / 2;
  context.drawImage(image, sourceX, sourceY, side, side, 10, 10, 108, 108);

  context.fillStyle = "#78645e";
  context.font = "13px cursive";
  context.textAlign = "center";
  context.textBaseline = "middle";
  const date = new Date(`${memory.date}T12:00:00`).toLocaleDateString(
    undefined,
    { month: "short", day: "numeric", year: "numeric" },
  );
  context.fillText(date, 64, 139, 112);

  for (const quality of [0.84, 0.8, 0.76, 0.72, 0.68]) {
    const blob = await canvasBlob(canvas, quality);
    if (blob.size <= MAX_PHOTO_BYTES) return blob;
  }

  throw new Error("The generated pin photo is larger than 40 KB.");
}

function blobToBase64(blob: Blob) {
  return blob.arrayBuffer().then((buffer) => {
    const bytes = new Uint8Array(buffer);
    let binary = "";
    for (const byte of bytes) binary += String.fromCharCode(byte);
    return btoa(binary);
  });
}

function base64ToBlob(value: string) {
  const binary = atob(value);
  const bytes = new Uint8Array(binary.length);
  for (let index = 0; index < binary.length; index += 1) {
    bytes[index] = binary.charCodeAt(index);
  }
  return new Blob([bytes], { type: "image/jpeg" });
}

function getUploadSecret(promptForSecret: boolean) {
  let secret = localStorage.getItem(UPLOAD_SECRET_KEY);
  if (!secret && promptForSecret) {
    secret = window.prompt("Enter the scrapbook pin upload passphrase")?.trim() ?? "";
    if (secret) localStorage.setItem(UPLOAD_SECRET_KEY, secret);
  }
  return secret;
}

export function requestDevicePhotoUploadSecret() {
  return Boolean(getUploadSecret(true));
}

async function sendPendingPhoto(promptForSecret: boolean) {
  const queuedPhoto = localStorage.getItem(PENDING_PHOTO_KEY);
  if (!queuedPhoto) return false;

  let secret = getUploadSecret(promptForSecret);
  if (!secret) return false;

  let response: Response;
  try {
    response = await fetch("/api/photos", {
      method: "POST",
      headers: {
        "Content-Type": "image/jpeg",
        "X-Upload-Secret": secret,
      },
      body: base64ToBlob(queuedPhoto),
    });
  } catch {
    return false;
  }

  if (response.status === 401) {
    localStorage.removeItem(UPLOAD_SECRET_KEY);
    if (promptForSecret) {
      secret = getUploadSecret(true);
      if (secret) {
        try {
          response = await fetch("/api/photos", {
            method: "POST",
            headers: {
              "Content-Type": "image/jpeg",
              "X-Upload-Secret": secret,
            },
            body: base64ToBlob(queuedPhoto),
          });
        } catch {
          return false;
        }
      } else {
        return false;
      }
    } else {
      return false;
    }
  }

  if (!response.ok) {
    return false;
  }

  localStorage.removeItem(PENDING_PHOTO_KEY);
  return true;
}

export async function syncDevicePhoto(
  memory: Pick<NewMemory, "media" | "date">,
  promptForSecret = false,
) {
  if (memory.media.kind !== "image") return true;

  const photo = await createPinPhoto(memory);
  localStorage.setItem(PENDING_PHOTO_KEY, await blobToBase64(photo));
  return sendPendingPhoto(promptForSecret);
}

export function retryPendingDevicePhoto(promptForSecret = false) {
  return sendPendingPhoto(promptForSecret);
}
