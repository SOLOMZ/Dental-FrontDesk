# Zero-Knowledge Email Inbox (Cloudflare Email Routing + R2 buffer)

Mail to the clinic's own domain reaches this computer without a mail server on it, and without an open port 25.

## Pieces

| File | Role |
|---|---|
| `worker.js` | Email Routing handler (`email()`) + authenticated pull/ack API (`fetch()`). Encrypts every message with ML-KEM-768 and ephemeral X25519 together + HKDF-SHA-256 + AES-256-GCM (EML1 envelope, suite `0x02`: safe while either of the two holds) before it touches R2. R2 `customMetadata` carries **zero** sender/recipient/subject plaintext. |
| `wrangler.toml` | Deploy config, R2 binding, and the full setup checklist in comments. |
| `../tools/mail_sync.py` | Local pull-sync agent: polls `/list`, downloads `/raw`, decrypts locally with your two private keys, writes atomically into a Maildir (`fsync` before `DELETE /ack`), the same mail only once (SHA-256 of all of it). |

## Envelope format (EML1, 72-byte header)

```
0..3   "EML1" magic
4      suite (0x02 = ML-KEM-768 and X25519 + HKDF-SHA256 + AES-256-GCM; 0x01 = without ML-KEM, only read)
5..7   flags (0)
8..11  key_id = SHA-256(recipient_pub)[0:4]   (rotation support)
12..43 ephemeral X25519 public key
44..59 HKDF salt
60..71 AES-GCM IV
72..   suite 2: the ML-KEM-768 ciphertext, 1088 bytes
then   ciphertext || 16-byte GCM tag
```

AAD binds everything before the ciphertext. The key comes from both secrets, ML-KEM first; `recipient_pub` = X25519 (32 bytes) and ML-KEM-768 (1184). Plaintext = `[u32le meta_len][metadata JSON][raw RFC 5322]`.

## Local key generation (private key never leaves the machine)

```bash
python ../tools/mail_sync.py --key inbox_private.pem keygen   # prints public key b64
```

## Verification

```bash
python ../tools/mail_sync.py self-test   # the real worker.js in Node (24.7 or later)
                                         # against the local side, tamper and
                                         # wrong-key rejection, Maildir dedupe
```

## Guardrails

- **Atomic write before ACK** — power loss mid-sync re-downloads safely; what is here already is acknowledged and not written twice.
- **Never trust MIME parsers in the main process** — parse `.eml` bytes in an isolated child worker before inserting into the local inbox.
- **Secrets** — `SYNC_TOKEN` = `openssl rand -hex 32`, stored via `wrangler secret put` (without one the Worker refuses everybody); R2 lifecycle expires `pending/` after 14–30 days.
- **Outbound replies** are NOT handled by Email Routing — wire Cloudflare Email Sending (paid) or an SMTP relay (SES/Postmark/Resend/Brevo) with matching DKIM/SPF/DMARC.

## An inbox from before December 2026

Its key was X25519 alone: mail recorded then could be read once there are quantum
computers. Run `keygen` on the same key file (the old key stays, mail that waits in R2
remains readable), store the new `RECIPIENT_PUBLIC_KEY_B64`, deploy again. The Worker
refuses the old, short key.

The decrypted mail lies readable in the Maildir, because mail programs read it there:
turn on the computer's disk encryption. While FrontDesk is disconnected (`Ctrl+X`)
nothing is fetched. Is the clinic's file not in its usual place, name it with `--db`.
