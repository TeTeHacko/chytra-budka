# Container build for the audio relay — used by server/docker-compose.yml
# (build context points here). The systemd/install.sh deployment keeps working
# from this same directory until the stack migration decommissions it; the
# planned `git mv relay/ server/relay/` happens at that point, not before.
FROM python:3.15-slim@sha256:65a65fc7b30b06cb6df4930fd4650697cb23f4c2698ab81fc87e4b031bc36928

RUN apt-get update \
    && apt-get install -y --no-install-recommends ffmpeg \
    && rm -rf /var/lib/apt/lists/*

# pip po instalaci pryč: za běhu ho nikdo nevolá a jeho _vendor (urllib3,
# msgpack, setuptools) drží v obrazu HIGH CVE, které Trivy blokuje a které
# ani nejnovější pip neopravuje.
RUN pip install --no-cache-dir "aiohttp>=3.9,<4" "prometheus-client>=0.20,<1" \
    "cryptography>=46,<51" \
 && pip uninstall -y pip

WORKDIR /app
COPY relay.py ./

COPY docker-entrypoint.sh /entrypoint.sh
RUN chmod +x /entrypoint.sh

# Distro security fixes the pinned base digest does not carry yet: the Trivy
# gate blocks fixable CVEs and a base image lags the distro by days. CI passes
# OS_UPDATES = build date, so this layer re-runs daily despite the layer cache
# (an unchanged RUN would otherwise be served from cache forever).
ARG OS_UPDATES=unset
RUN echo "os updates: $OS_UPDATES" \
 && apt-get update \
 && DEBIAN_FRONTEND=noninteractive apt-get upgrade -y --no-install-recommends \
 && rm -rf /var/lib/apt/lists/*

EXPOSE 8765
HEALTHCHECK --interval=30s --timeout=5s --retries=3 CMD \
    python -c "import urllib.request,sys; sys.exit(0 if urllib.request.urlopen('http://127.0.0.1:8765/health', timeout=4).status==200 else 1)"

ENTRYPOINT ["/entrypoint.sh"]
