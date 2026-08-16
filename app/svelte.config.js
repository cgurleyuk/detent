import { vitePreprocess } from "@sveltejs/vite-plugin-svelte";

// vitePreprocess is what lets <script lang="ts"> work in a component. Without
// it, Svelte sees TypeScript syntax as a parse error.
export default { preprocess: vitePreprocess() };
