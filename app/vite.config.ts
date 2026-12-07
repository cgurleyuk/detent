import { svelte } from "@sveltejs/vite-plugin-svelte";
import { defineConfig } from "vite";

export default defineConfig({
  plugins: [svelte()],

  // Relative asset URLs, so the bundle works from whatever path it is served
  // under. It is published at zeptoblog.com/detent/, and with Vite's default
  // of "/" the page would fetch /assets/... -- the blog's own assets folder.
  base: "./",

  server: {
    fs: {
      // src/proto/constants.ts imports ../../../protocol/constants.json, which
      // is outside this project root. Vite refuses to serve files above the
      // root by default, so the dev server needs it allowed explicitly. The
      // alternative -- copying the JSON into app/ -- would create a second
      // artifact that can go stale, which is the exact thing protocol/ exists
      // to prevent.
      allow: [".", "../protocol"],
    },
  },

  build: {
    // A plain static bundle. Nothing here is served by a backend: the page
    // talks to the board directly over WebHID, so `dist/` can be opened from
    // any static host -- as long as it is https or localhost, since WebHID
    // needs a secure context.
    target: "es2022",
  },
});
