#!/usr/bin/env bash
# check_pqc.sh - Post-quantum readiness checks (docs/pqc-playbook.md).
#
# 1. Lists TLS 1.3 groups supported by the local OpenSSL build (needs 3.5+
#    for native ML-KEM / ML-DSA / SLH-DSA and the X25519MLKEM768 hybrid).
# 2. Probes a target host for hybrid post-quantum key exchange negotiation.
# 3. Audits local TLS endpoints for lingering TLS 1.2 (zero PQC there).
#
# Usage:
#   ./tools/check_pqc.sh                    # local build audit only
#   ./tools/check_pqc.sh your-domain.com    # + remote hybrid KEX probe
set -u

OPENSSL="${OPENSSL:-openssl}"

echo "== OpenSSL version =="
"$OPENSSL" version

echo
echo "== TLS 1.3 groups supported by this build =="
if "$OPENSSL" list -tls1_3 -tls-groups 2>/dev/null; then
    :
else
    echo "(this OpenSSL build does not list TLS 1.3 groups; upgrade to 3.5 LTS"
    echo " for native ML-KEM and X25519MLKEM768 hybrid support)"
fi

if "$OPENSSL" list -public 2>/dev/null | grep -qiE 'ML-KEM|ML-DSA|SLH-DSA'; then
    echo
    echo "== PQC algorithms present in this build =="
    "$OPENSSL" list -public 2>/dev/null | grep -iE 'ML-KEM|ML-DSA|SLH-DSA|X25519MLKEM' || true
else
    echo
    echo "NOTE: no ML-KEM/ML-DSA/SLH-DSA providers found in this build."
fi

TARGET="${1:-}"
if [ -n "$TARGET" ]; then
    echo
    echo "== Hybrid KEX probe: $TARGET =="
    echo "-- negotiate X25519MLKEM768 (preferred) falling back to X25519:"
    "$OPENSSL" s_client -connect "${TARGET}:443" -groups X25519MLKEM768:X25519 \
        -brief 2>&1 | grep -iE "group|Negotiated|TLS1.3|error" | head -8 || \
        echo "probe failed (host unreachable or no TLS 1.3)"
    echo
    echo "-- TLS 1.2 audit (TLS 1.2 gets ZERO post-quantum protection):"
    "$OPENSSL" s_client -connect "${TARGET}:443" -tls1_2 -brief 2>&1 | \
        grep -iE "Protocol|error|refused" | head -4 || true
    echo
    echo "If the hybrid probe negotiates X25519MLKEM768, traffic is secure"
    echo "unless BOTH classical X25519 and ML-KEM-768 are broken (HNDL-safe)."
else
    echo
    echo "(pass a hostname as \$1 to probe hybrid X25519MLKEM768 negotiation)"
fi