#!/bin/sh
# Regenerates the embedded, gzipped web UI after editing index.html.
# The .gz is committed so the firmware builds without extra tooling.
set -e
cd "$(dirname "$0")"
gzip -9 -c index.html > ../components/web_ui/assets/index.html.gz
ls -l ../components/web_ui/assets/index.html.gz
