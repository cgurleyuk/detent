import { mount } from "svelte";
import App from "./App.svelte";
import "./app.css";

// Svelte 5 mounts with `mount()`. Svelte 4's `new App({ target })` is gone --
// worth knowing, because most examples online still show the old form.
const target = document.getElementById("app");
if (!target) throw new Error("no #app element to mount into");

export default mount(App, { target });
