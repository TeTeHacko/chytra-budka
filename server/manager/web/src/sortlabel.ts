import type { SortMode } from "./order";
import { t } from "./i18n";
export const sortLabel = (m: SortMode): string =>
  ({ custom: t("vlastní (přetažením)", "custom (drag to reorder)"), name: t("název", "name"),
     online: t("online první", "online first"), activity: t("poslední aktivita", "last activity") })[m];
