import { render } from "preact";
import { App } from "./app";
import { startPwa } from "./pwa";
import { connectWs, refreshAuth, refreshDevices } from "./store";
import "./tokens.css"; // shared with the board's web UI — first, so styles.css can refine
import "./styles.css";

refreshAuth()
  .then((st) => {
    if (st.logged_in || st.mode === "off") {
      refreshDevices().catch(() => undefined);
      connectWs();
    }
  })
  .catch(() => undefined);
render(<App />, document.getElementById("app")!);
startPwa();
