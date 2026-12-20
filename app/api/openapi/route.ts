import {
  DEVICE_PHOTO_HEIGHT,
  DEVICE_PHOTO_WIDTH,
  MAX_DEVICE_PHOTO_BYTES,
} from "@/lib/device-photo-server";

const openApiSpec = {
  openapi: "3.1.0",
  info: {
    title: "Birthday Scrapbook & ESP32 Pin API",
    version: "1.0.0",
    description:
      "Interactive API docs for checking the ESP32 device photo endpoints, scrapbook note board, and Cloudinary media helpers.",
  },
  servers: [{ url: "/" }],
  tags: [
    { name: "Device Pin", description: "ESP32 photo fetch, status, upload, and delete" },
    { name: "Notes", description: "Turso-backed scrapbook note board" },
    { name: "Cloudinary", description: "Cloudinary config, media listing, deletion, and signing" },
  ],
  components: {
    securitySchemes: {
      deviceBearer: {
        type: "http",
        scheme: "bearer",
        description: "Value of the DEVICE_TOKEN environment variable (used by the ESP32).",
      },
      uploadSecret: {
        type: "apiKey",
        in: "header",
        name: "x-upload-secret",
        description: "Value of the UPLOAD_SECRET environment variable (used for status/upload/delete).",
      },
    },
  },
  paths: {
    "/api/latest": {
      get: {
        tags: ["Device Pin"],
        summary: "Get the latest photo for the ESP32",
        description:
          "Returns the latest stored 128×160 baseline JPEG image, or 304 if If-None-Match matches the current ETag.",
        security: [{ deviceBearer: [] }],
        parameters: [
          {
            name: "If-None-Match",
            in: "header",
            required: false,
            schema: { type: "string" },
            description: 'Optional ETag from a previous response (e.g. "1730000000000-uuid").',
          },
        ],
        responses: {
          "200": {
            description: "Latest baseline JPEG image",
            headers: {
              ETag: { schema: { type: "string" } },
            },
            content: {
              "image/jpeg": { schema: { type: "string", format: "binary" } },
            },
          },
          "304": { description: "Photo unchanged (ETag matched If-None-Match)" },
          "401": { description: "Unauthorized (missing or wrong DEVICE_TOKEN)" },
          "404": { description: "No photo available" },
          "503": { description: "DEVICE_TOKEN not configured or Cloudinary read failed" },
        },
      },
    },
    "/api/status": {
      get: {
        tags: ["Device Pin"],
        summary: "Check latest uploaded device photo metadata",
        security: [{ uploadSecret: [] }],
        responses: {
          "200": {
            description: "Latest photo id and timestamp",
            content: {
              "application/json": {
                schema: {
                  type: "object",
                  properties: {
                    latestId: { type: ["string", "null"] },
                    latestAt: { type: ["string", "null"], format: "date-time" },
                  },
                },
              },
            },
          },
          "401": { description: "Unauthorized (missing or wrong UPLOAD_SECRET)" },
          "503": { description: "UPLOAD_SECRET not configured or Cloudinary read failed" },
        },
      },
    },
    "/api/photos": {
      post: {
        tags: ["Device Pin"],
        summary: "Upload a baseline 128×160 JPEG for the ESP32",
        description: `Must have Content-Type: image/jpeg, dimensions ${DEVICE_PHOTO_WIDTH}×${DEVICE_PHOTO_HEIGHT}, baseline SOF0 JPEG, and size <= ${MAX_DEVICE_PHOTO_BYTES} bytes.`,
        security: [{ uploadSecret: [] }],
        requestBody: {
          required: true,
          content: {
            "image/jpeg": {
              schema: { type: "string", format: "binary" },
            },
          },
        },
        responses: {
          "201": {
            description: "Photo stored",
            content: {
              "application/json": {
                schema: {
                  type: "object",
                  properties: { id: { type: "string" } },
                },
              },
            },
          },
          "400": { description: "Invalid JPEG or wrong dimensions" },
          "401": { description: "Unauthorized" },
          "413": { description: `Photo larger than ${MAX_DEVICE_PHOTO_BYTES} bytes` },
          "415": { description: "Content-Type must be image/jpeg" },
          "503": { description: "UPLOAD_SECRET not configured or Cloudinary write failed" },
        },
      },
    },
    "/api/photos/{id}": {
      delete: {
        tags: ["Device Pin"],
        summary: "Delete a stored device photo by id",
        security: [{ uploadSecret: [] }],
        parameters: [
          {
            name: "id",
            in: "path",
            required: true,
            schema: { type: "string" },
            description: "Photo ID returned by POST /api/photos or GET /api/status.",
          },
        ],
        responses: {
          "200": { description: "Photo deleted" },
          "400": { description: "Invalid photo id" },
          "401": { description: "Unauthorized" },
          "404": { description: "Photo not found" },
          "503": { description: "UPLOAD_SECRET not configured or Cloudinary error" },
        },
      },
    },
    "/api/note": {
      get: {
        tags: ["Notes"],
        summary: "Read the saved scrapbook note board",
        responses: {
          "200": { description: "Stored note board payload" },
          "503": { description: "Database error" },
        },
      },
      post: {
        tags: ["Notes"],
        summary: "Save the scrapbook note board",
        requestBody: {
          required: true,
          content: {
            "application/json": {
              schema: {
                type: "object",
                required: ["notes"],
                properties: {
                  notes: { type: "array", items: { type: "object" } },
                  cover: { type: ["object", "null"] },
                  memories: { type: ["array", "null"], items: { type: "object" } },
                  deletedCloudinaryPublicIds: { type: ["array", "null"], items: { type: "string" } },
                  albums: { type: ["array", "null"], items: { type: "object" } },
                  since: { type: ["string", "null"] },
                },
              },
            },
          },
        },
        responses: {
          "200": { description: "Saved" },
          "400": { description: "Invalid request body" },
          "503": { description: "Database error" },
        },
      },
      delete: {
        tags: ["Notes"],
        summary: "Delete the saved scrapbook note board",
        responses: {
          "200": { description: "Deleted" },
          "503": { description: "Database error" },
        },
      },
    },
    "/api/cloudinary-config": {
      get: {
        tags: ["Cloudinary"],
        summary: "Get public Cloudinary cloudName and apiKey",
        responses: {
          "200": { description: "Public Cloudinary configuration" },
          "500": { description: "Cloudinary not configured" },
        },
      },
    },
    "/api/cloudinary-media": {
      get: {
        tags: ["Cloudinary"],
        summary: "List Cloudinary media",
        responses: {
          "200": { description: "Media list" },
        },
      },
      delete: {
        tags: ["Cloudinary"],
        summary: "Delete a Cloudinary asset",
        requestBody: {
          required: true,
          content: {
            "application/json": {
              schema: {
                type: "object",
                required: ["publicId"],
                properties: {
                  publicId: { type: "string" },
                  resourceType: { type: "string", enum: ["image", "video"] },
                },
              },
            },
          },
        },
        responses: {
          "200": { description: "Deleted" },
          "400": { description: "Invalid request body or publicId" },
          "502": { description: "Cloudinary deletion failed" },
          "503": { description: "Cloudinary error" },
        },
      },
    },
    "/api/sign-cloudinary-params": {
      post: {
        tags: ["Cloudinary"],
        summary: "Sign upload parameters for Cloudinary",
        requestBody: {
          required: true,
          content: {
            "application/json": {
              schema: {
                type: "object",
                required: ["paramsToSign"],
                properties: {
                  paramsToSign: { type: "object", additionalProperties: true },
                },
              },
            },
          },
        },
        responses: {
          "200": { description: "Signed signature" },
          "400": { description: "Invalid body or missing paramsToSign" },
          "500": { description: "Cloudinary not configured" },
        },
      },
    },
  },
};

export async function GET() {
  return Response.json(openApiSpec, {
    headers: { "Cache-Control": "no-store" },
  });
}
