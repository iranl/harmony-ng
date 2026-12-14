import '@testing-library/jest-dom/vitest';

// Svelte's size bindings (bind:offsetWidth) observe with ResizeObserver, which jsdom lacks. jsdom
// lays nothing out either, so an observer that never reports keeps the sizes at 0.
globalThis.ResizeObserver ??= class {
  observe(): void {}
  unobserve(): void {}
  disconnect(): void {}
};
