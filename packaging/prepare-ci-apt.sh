#!/usr/bin/env bash
# Prepare the official Ubuntu mirrors in a disposable CI container. Minimal
# images lack CA certificates (and Ubuntu 16.04 also lacks the HTTPS transport),
# so bootstrap both over HTTP first; APT still authenticates signed metadata and
# package hashes. All later downloads use HTTPS.
set -euo pipefail
export DEBIAN_FRONTEND=noninteractive
APT_OPTIONS=(
    -o APT::Update::Error-Mode=any
    -o Acquire::Retries=3
    -o Acquire::http::Timeout=30
    -o Acquire::https::Timeout=30
)
if ! dpkg-query -W -f='${Status}' ca-certificates 2>/dev/null | grep -qx 'install ok installed' \
    || [[ ! -x /usr/lib/apt/methods/https ]]; then
    apt-get update "${APT_OPTIONS[@]}"
    apt-get install -y --no-install-recommends "${APT_OPTIONS[@]}" \
        ca-certificates apt-transport-https
fi
sed -i -E 's#http://(archive[.]ubuntu[.]com/ubuntu|security[.]ubuntu[.]com/ubuntu|ports[.]ubuntu[.]com/ubuntu-ports)#https://\1#g; s#://security[.]ubuntu[.]com/ubuntu#://archive.ubuntu.com/ubuntu#g' /etc/apt/sources.list
apt-get update "${APT_OPTIONS[@]}"
