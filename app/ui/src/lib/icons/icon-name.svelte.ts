import { iconFileLabel, isGuidFilename, loadStockIcons, type StockIcons } from './icon-catalog';

/** The stock icons' names; null until a name was asked for and they were read. */
let stock = $state.raw<StockIcons | null>(null);
let reading: Promise<void> | undefined;

async function readStock(): Promise<void> {
  try {
    stock = await loadStockIcons();
  } catch {
    // The set is a file of the app: a page offline after an update names the icons by their files.
    stock = {};
  }
}

/**
 * The name of a stored icon file, as the icon picker shows it: a stock icon's own name, another
 * file's name as words. The stock names are read the first time one is asked for, so call it from
 * a template or a `$derived`; until then an icon whose file name is an id has no name (`''`).
 */
export function storedIconName(file: string): string {
  // An uploaded icon is never in the stock set.
  if (/^custom_/i.test(file)) return iconFileLabel(file);
  if (!stock) {
    reading ??= readStock();
    return isGuidFilename(file) ? '' : iconFileLabel(file);
  }
  return (stock[file] ?? stock[`${file}.png`])?.[0] || iconFileLabel(file);
}
