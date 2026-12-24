#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# Starts PSXR: the AppImage's AppRun, and `psxr` in the Linux tarball. The libraries it was built with are in
# lib/; the only thing the system may keep elsewhere is its certificates, for downloads (Debian's place is the
# one built in).
HERE=$(dirname "$(readlink -f "$0")")
[ -d "$HERE/usr/bin" ] && HERE=$HERE/usr
if [ -z "$PSXR_CA_BUNDLE" ] && [ ! -e /etc/ssl/certs/ca-certificates.crt ]; then
  for f in /etc/pki/tls/certs/ca-bundle.crt /etc/ssl/ca-bundle.pem /etc/pki/ca-trust/extracted/pem/tls-ca-bundle.pem \
           /etc/ssl/cert.pem; do
    [ -e "$f" ] && { PSXR_CA_BUNDLE=$f; export PSXR_CA_BUNDLE; break; }
  done
fi
exec "$HERE/bin/psxr" "$@"
