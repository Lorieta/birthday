This is a [Next.js](https://nextjs.org) project bootstrapped with [`create-next-app`](https://nextjs.org/docs/app/api-reference/cli/create-next-app).

## Getting Started

First, run the development server:

```bash
npm run dev
# or
yarn dev
# or
pnpm dev
# or
bun dev
```

Open [http://localhost:3000](http://localhost:3000) with your browser to see the result.

You can start editing the page by modifying `app/page.tsx`. The page auto-updates as you edit the file.

This project uses [`next/font`](https://nextjs.org/docs/app/building-your-application/optimizing/fonts) to automatically optimize and load [Geist](https://vercel.com/font), a new font family for Vercel.

## Learn More

To learn more about Next.js, take a look at the following resources:

- [Next.js Documentation](https://nextjs.org/docs) - learn about Next.js features and API.
- [Learn Next.js](https://nextjs.org/learn) - an interactive Next.js tutorial.

You can check out [the Next.js GitHub repository](https://github.com/vercel/next.js) - your feedback and contributions are welcome!

## Deploy on Netlify

Connect the repo to Netlify. Build settings are in `netlify.toml` (`npm run build`, publish `.next`).

Add `CLOUDINARY_URL` under **Site configuration → Environment variables** using the value from `.env.local`. The note board is stored as a private raw JSON asset in Cloudinary, so notes and memory titles/captions persist across browsers and deploys; albums remain in browser localStorage.

## Pin photo API

The pin endpoints use a Netlify Blobs store named `device`. Set two different,
strong secrets in `.env.local` and in Netlify's environment variables. Also
configure `CLOUDINARY_URL` in Netlify so scrapbook media uploads work there.
Set these variables for the production deploy context (and any other context
where people will upload photos), then redeploy:

- `DEVICE_TOKEN` is sent by the pin as `Authorization: Bearer <token>` to
  `GET /api/latest`.
- `UPLOAD_SECRET` is entered in a browser the first time a photo is added. It
  is kept in that browser's localStorage and sent only to the same-origin
  `POST /api/photos` endpoint.

When a user adds a new still-photo memory, the scrapbook creates a 128×160
JPEG and sends it to that endpoint. Netlify Blobs persists it across function
invocations and deploys; Netlify supplies the store context at runtime. The
ESP32 then retrieves it from `/api/latest` on its next poll.

The API keeps uploaded 128×160 baseline JPEGs in history so deleting the
latest photo can fall back to the previous one. Only new still photos are
copied to the pin; existing scrapbook media, videos, and edits are unchanged.
Failed uploads are queued in the browser and retried when connectivity returns
or when the user chooses Retry. The scrapbook itself has no sign-in, so this
upload passphrase gates pin uploads but does not make the site private.
