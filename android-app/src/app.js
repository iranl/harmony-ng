/**
 * Harmony Hub Web & Android App - Modular Index
 */
export * from './app/app_icons_ui.js';
import { HarmonyAppNetPair } from './app/app_netpair.js';

export class HarmonyApp extends HarmonyAppNetPair {}

document.addEventListener('DOMContentLoaded', () => {
  const app = new HarmonyApp();
  window.harmonyApp = app;
  app.init();
});
