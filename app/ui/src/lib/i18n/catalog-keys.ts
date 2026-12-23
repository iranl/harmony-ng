/**
 * The keys every catalogue is built along. The build replaces this module with the keys alone
 * (`packCatalogs()`, scripts/pack-catalogs.ts), so loading a language never loads English's texts.
 */
import { keysOf } from './catalog-pack';
import en from './locales/en';

export default keysOf(en);
