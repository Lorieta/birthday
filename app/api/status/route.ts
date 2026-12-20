import { connection } from "next/server";
import {
  checkDeviceAuthorization,
  DEVICE_LATEST_KEY,
  devicePhotoStore,
} from "@/lib/device-photo-server";

const NO_STORE = { "Cache-Control": "no-store" };

export async function GET(request: Request) {
  await connection();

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

  try {
    const store = devicePhotoStore();
    const latestEntry = await store.get(DEVICE_LATEST_KEY, {
      consistency: "strong",
      type: "json",
    });
    const latest = latestEntry as { id?: unknown; createdAt?: unknown } | null;
    return Response.json(
      {
        latestId:
          typeof latest?.id === "string" && latest.id ? latest.id : null,
        latestAt:
          typeof latest?.id === "string" &&
          latest.id &&
          typeof latest.createdAt === "string"
            ? latest.createdAt
            : null,
      },
      { headers: NO_STORE },
    );
  } catch (error) {
    console.error("Failed to read device photo status:", error);
    return Response.json(
      { error: "Could not load photo status." },
      { status: 503, headers: NO_STORE },
    );
  }
}
