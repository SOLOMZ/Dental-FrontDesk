# Post-Quantum Cryptography Playbook

> PQC adoption is an infrastructure and
> dependency migration, not custom algorithm engineering. Modern runtimes and
> TLS libraries ship NIST-standardized quantum-resistant primitives natively —
> stop "harvest now, decrypt later" (HNDL) exposure immediately via hybrid
> key exchange before overhauling long-lived certificates and signatures.

## 1. Target algorithms

| Cryptographic Role | Vulnerable Classical | NIST PQC Standard | Implementation Guidance |
|---|---|---|---|
| Key Exchange / Encapsulation | RSA-KEM, DH, ECDH | **ML-KEM** (FIPS 203) | Deploy first in hybrid mode (`X25519MLKEM768`) over TLS 1.3 to defeat HNDL. |
| General Digital Signatures | RSA-PSS, ECDSA, EdDSA | **ML-DSA** (FIPS 204) | Certificates, code signing, APIs, JWTs (RFC 9964). |
| Conservative Backup Signatures | RSA, ECDSA | **SLH-DSA** (FIPS 205) | Hash-based fallback; slower, large signatures — reserve for long-lived root artifacts. |
| Symmetric Encryption & Hashing | AES-128 (upgrade key size) | **AES-256 / SHA-3** | Retain; standardize 256-bit keys for data at rest. |

In progress: NIST selected **HQC** as a non-lattice backup KEM and is
finalizing a **FALCON**-derived signature standard for size-constrained
environments.

Symmetric ciphers (AES-256) remain quantum-resilient — no replacement needed.

## 2. Production library & runtime support

Do **not** roll your own primitives or ship prototyping libraries like
`liboqs` to production. Upgrade to mainstream runtimes with side-channel
hardened implementations:

- **OpenSSL 3.5 LTS** — native ML-KEM, ML-DSA, SLH-DSA; negotiates hybrid
  `X25519MLKEM768` by default in TLS 1.3. *(This repo builds against
  OpenSSL 3.5.8 — see `tools/check_pqc.sh`.)*
- **Go 1.26/1.27** — `crypto/mlkem`; `X25519MLKEM768` + NIST-curve hybrids
  by default when `CurvePreferences` is nil.
- **Java JDK 25.0.5 LTS / 27** — ML-KEM/ML-DSA; hybrid TLS 1.3 KEX by
  default via JEP 527.
- **NGINX** (against OpenSSL 3.5) with `ssl_ecdh_curve auto`; **Envoy 1.40+**
  includes `X25519MLKEM768` in default curves.
- **Python `cryptography` 47+**, Rust `aws-lc-rs`, .NET 10/11 (OpenSSL 3.5+
  on Linux / updated Windows).

## 3. Phased implementation playbook

1. **Cryptographic inventory:** static code scans, container binary
   analysis, network TLS inspection → CBOM; uncover hardcoded keys / shadow
   crypto.
2. **Prioritize by HNDL exposure:** rank by data confidentiality lifetime +
   criticality. Migrate **key exchange ahead of TLS certificates** — session
   traffic recorded today can be decrypted later; nobody can retroactively
   forge a past handshake signature.
3. **Hybrid TLS 1.3 across every hop:** client-to-edge *and* CDN-to-origin /
   service-mesh hops negotiate `X25519MLKEM768` (secure unless BOTH
   classical and lattice are broken).
4. **Verify negotiation & fallback:**

   ```bash
   ./tools/check_pqc.sh                # local build audit
   ./tools/check_pqc.sh your-domain.com  # hybrid KEX probe + TLS1.2 audit
   ```

   Log the negotiated TLS group in production telemetry to detect silent
   downgrades.
5. **Crypto-agility before PKI overhaul:** abstract algorithm selection into
   configuration-driven providers before migrating X.509, code signing, and
   internal PKIs to ML-DSA / composite certificates.

## 4. Common engineering pitfalls

- **TLS 1.2 gets zero PQC** — hybrid KEX is TLS 1.3-only; audit and retire
  TLS 1.2 endpoints.
- **Pinned config lists block upgrades** — hardcoded `ssl_ecdh_curve`
  (NGINX), non-nil `CurvePreferences` (Go), custom `ecdh_curves` (Envoy)
  override runtime hybrid defaults.
- **Middlebox/DPI failures** — larger hybrid ClientHello spans multiple TCP
  segments; older firewalls/inspection proxies may drop it. Test partner
  networks before global rollout.
- **Oversized signatures break schemas** — ML-DSA keys/signatures are far
  larger than ECDSA; audit fixed-length DB columns, JWT headers, IoT packet
  buffers first. *(Relevant here: `fd_protocol.h` wire records and the
  audit-log hash columns were sized with this in mind.)*

## 5. Compliance & deprecation timeline

| When | Milestone |
|---|---|
| Aug 2024 | FIPS 203/204/205 finalized for production adoption. |
| Oct 2026 | NIST IR 8547 final: migration roadmap + deprecation schedule. |
| Jan 2027 | CNSA 2.0 acquisition mandate begins (US national security systems). |
| After 2030 | Classical public-key (RSA, ECDSA, EdDSA, DH, ECDH) deprecated at all key sizes. |
| After 2035 | Full disallowance under NIST standards; EU migration targets align. |

## 6. Where PQC touches this repo

- **Email inbox envelope** (`cloudflare/worker.js`, `tools/mail_sync.py`):
  suite `0x02` = ML-KEM-768 and X25519 + HKDF-SHA-256 + AES-256-GCM. Mail in
  suite `0x01`, without ML-KEM, is still read.
- **Every connection of the programs** (`src/client/fd_net.c`): TLS 1.3 with
  `X25519MLKEM768` or none; `fd_host` (Mbed TLS with mlkem-native) the same.
- **The disk** (`src/storage/fd_vault.c`): AES-256, no public keys. See
  [security.md](security.md).
- **Text messages and insurers** (`src/client/fd_send.c`): through `fd_net.c` as well, so the same.
- **`fd_server`**: on this computer only, with a sign-in but without encryption of its own. A TLS proxy in front of it
  needs `X25519MLKEM768` too, and certificates pinned for each computer; ML-DSA ones once they are to be had.