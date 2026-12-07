import { t } from "../i18n";
import { PhotoBrowser } from "./photobrowser";

export function GalleryView() {
  return (
    <div>
      <h1 class="sr-only">{t("Galerie", "Gallery")}</h1>
      <PhotoBrowser />
    </div>
  );
}
