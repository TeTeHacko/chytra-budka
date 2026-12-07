#!/bin/sh
# Migrate, then serve. Single process, single replica (see server/README.md).
set -eu
alembic upgrade head
# nginx is another container: without this uvicorn ignores X-Forwarded-For and
# every client looks like nginx (login rate limit, audit). Trust the private
# ranges only; override with the proxy's network.
exec uvicorn budka_manager.main:app --host 0.0.0.0 --port 8080 --no-access-log \
    --forwarded-allow-ips "${CB_FORWARDED_ALLOW_IPS:-10.0.0.0/8,172.16.0.0/12,192.168.0.0/16}"
