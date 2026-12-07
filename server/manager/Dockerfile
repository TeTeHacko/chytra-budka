# budka-manager: SPA build stage + python runtime.
FROM node:26-alpine@sha256:8996bb5821d62a8fd9bb27c1cb07462f3fdce6e47d640c6a881ead0b064ce216 AS web
WORKDIR /web
COPY web/package.json web/package-lock.json ./
RUN npm ci --no-audit --no-fund
COPY web/ ./
RUN npm run build

# Espressif's gdb for the coredump collector (#214): esp-coredump drives it to get a
# backtrace out of a board's dump. The tarball is pinned by sha256; only the
# Python 3.13 build is kept (the runtime image is Debian 13 = python 3.13 for
# gdb's embedded interpreter; the no-python build cannot unwind, verified by fw).
FROM python:3.15-slim@sha256:65a65fc7b30b06cb6df4930fd4650697cb23f4c2698ab81fc87e4b031bc36928 AS gdb
ARG TARGETARCH
ARG GDB_VER=17.1_20260402
ARG GDB_SHA_AMD64=73bc6c4e50b06dceb60e94b53aded61b7769be3cf563572269d9c8d643db8e95
# ROM ELF of the ESP32-S3: names the ROM frames of a crash (a "??" otherwise)
ARG ROM_VER=20241011
ARG ROM_SHA=921f000164a421c7628fbfee55b173384aafaa51883adc65cd27bf9b0af9e9a9
ARG GDB_SHA_ARM64=00290ffe21b2916ffd343fd28ac34fc8b93e99b992a3656fa09b4f2bdc564bea
RUN set -eux; \
    apt-get update; apt-get install -y --no-install-recommends ca-certificates curl; \
    case "${TARGETARCH:-amd64}" in \
      amd64) arch=x86_64; sha="$GDB_SHA_AMD64" ;; \
      arm64) arch=aarch64; sha="$GDB_SHA_ARM64" ;; \
      *) echo "no gdb build for ${TARGETARCH}"; exit 1 ;; \
    esac; \
    curl -fsSL -o /tmp/gdb.tgz "https://github.com/espressif/binutils-gdb/releases/download/esp-gdb-v${GDB_VER}/xtensa-esp-elf-gdb-${GDB_VER}-${arch}-linux-gnu.tar.gz"; \
    echo "${sha}  /tmp/gdb.tgz" | sha256sum -c -; \
    mkdir /opt/gdb; tar xzf /tmp/gdb.tgz -C /opt/gdb --strip-components=1; \
    cd /opt/gdb/bin && ls | grep -v '^xtensa-esp-elf-gdb-3.13$' | xargs rm -f; \
    curl -fsSL -o /tmp/rom.tgz "https://github.com/espressif/esp-rom-elfs/releases/download/${ROM_VER}/esp-rom-elfs-${ROM_VER}.tar.gz"; \
    echo "${ROM_SHA}  /tmp/rom.tgz" | sha256sum -c -; \
    mkdir /opt/rom; tar xzf /tmp/rom.tgz -C /opt/rom esp32s3_rev0_rom.elf

FROM python:3.15-slim@sha256:65a65fc7b30b06cb6df4930fd4650697cb23f4c2698ab81fc87e4b031bc36928

WORKDIR /app
COPY pyproject.toml ./
COPY budka_manager ./budka_manager
# pip po instalaci pryč: za běhu ho nikdo nevolá a jeho _vendor (urllib3,
# msgpack, setuptools) drží v obrazu HIGH CVE, které Trivy blokuje a které
# ani nejnovější pip neopravuje.
# esp-coredump: the decoder the coredump collector runs (#214); pinned.
RUN pip install --no-cache-dir . "esp-coredump==1.18.1" \
 && pip uninstall -y pip

COPY alembic.ini ./
COPY alembic ./alembic
COPY --from=web /web/dist ./web/dist
COPY entrypoint.sh /entrypoint.sh
RUN chmod +x /entrypoint.sh

# Distro security fixes the pinned base digest does not carry yet: the Trivy
# gate blocks fixable CVEs and a base image lags the distro by days. CI passes
# OS_UPDATES = build date, so this layer re-runs daily despite the layer cache
# (an unchanged RUN would otherwise be served from cache forever).
ARG OS_UPDATES=unset
RUN echo "os updates: $OS_UPDATES" \
 && apt-get update \
 && DEBIAN_FRONTEND=noninteractive apt-get upgrade -y --no-install-recommends \
 && DEBIAN_FRONTEND=noninteractive apt-get install -y --no-install-recommends \
      libpython3.13 libpython3.13-stdlib libatomic1 \
 && rm -rf /var/lib/apt/lists/*

# gdb for the coredump decode (#214); needs the Debian python3.13 libs above
COPY --from=gdb /opt/gdb /opt/gdb
COPY --from=gdb /opt/rom /opt/rom
ENV CB_COREDUMP_GDB=/opt/gdb/bin/xtensa-esp-elf-gdb-3.13 \
    CB_COREDUMP_ROM_ELF=/opt/rom/esp32s3_rev0_rom.elf

# The running build for /api/version and the UI footer (#128). Last, so a new
# sha only rebuilds this metadata layer; a local `docker build` says "dev".
ARG BUILD_SHA=dev
ARG BUILD_TIME=
ENV CB_BUILD_SHA=$BUILD_SHA CB_BUILD_TIME=$BUILD_TIME

VOLUME ["/data", "/ota", "/photos"]
EXPOSE 8080

HEALTHCHECK --interval=30s --timeout=5s --retries=3 CMD \
    python -c "import urllib.request,sys; sys.exit(0 if urllib.request.urlopen('http://127.0.0.1:8080/healthz', timeout=4).status==200 else 1)"

ENTRYPOINT ["/entrypoint.sh"]
