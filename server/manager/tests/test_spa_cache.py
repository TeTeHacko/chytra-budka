"""index.html is revalidated on every load; hashed bundles are immutable."""

import httpx
from budka_manager.api import SpaFiles
from fastapi import FastAPI


async def test_spa_cache_headers(tmp_path):
    (tmp_path / "assets").mkdir()
    (tmp_path / "index.html").write_text("<html></html>")
    (tmp_path / "favicon.ico").write_bytes(b"ico")
    (tmp_path / "assets" / "index-abc.js").write_text("x")
    app = FastAPI()
    app.mount("/", SpaFiles(directory=tmp_path, html=True), name="spa")
    async with httpx.AsyncClient(transport=httpx.ASGITransport(app=app), base_url="http://t") as c:
        assert (await c.get("/")).headers["cache-control"] == "no-cache"
        assert (await c.get("/favicon.ico")).headers["cache-control"] == "no-cache"
        assert "immutable" in (await c.get("/assets/index-abc.js")).headers["cache-control"]
