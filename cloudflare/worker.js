// worker.js - Zero-Knowledge Cloudflare Email Worker
// (ML-KEM-768 and X25519 together + HKDF-SHA256 + AES-256-GCM: safe while either one holds)

const MAGIC = new Uint8Array([0x45, 0x4d, 0x4c, 0x31]); // "EML1"
const SUITE_HYBRID = 0x02; // 0x01, X25519 alone, is no longer written; mail_sync.py still reads it
const HEADER_LEN = 72;
const X25519_LEN = 32;
const MLKEM_LEN = 1184;
const MAX_EMAIL_BYTES = 25 * 1024 * 1024; // 25 MiB cap for Worker memory safety

function base64ToBytes(b64) {
  const bin = atob(b64.trim());
  const bytes = new Uint8Array(bin.length);
  for (let i = 0; i < bin.length; i++) {
    bytes[i] = bin.charCodeAt(i);
  }
  return bytes;
}

function bytesToBase64url(bytes) {
  return btoa(String.fromCharCode(...bytes)).replace(/\+/g, "-").replace(/\//g, "_").replace(/=+$/, "");
}

function bytesToHex(bytes) {
  return [...bytes].map((b) => b.toString(16).padStart(2, "0")).join("");
}

function concatBytes(...arrays) {
  const total = arrays.reduce((sum, a) => sum + a.byteLength, 0);
  const out = new Uint8Array(total);
  let offset = 0;
  for (const arr of arrays) {
    out.set(arr, offset);
    offset += arr.byteLength;
  }
  return out;
}

async function constantTimeEqualStr(a, b) {
  const enc = new TextEncoder();
  const [ha, hb] = await Promise.all([
    crypto.subtle.digest("SHA-256", enc.encode(a)),
    crypto.subtle.digest("SHA-256", enc.encode(b)),
  ]);
  return crypto.subtle.timingSafeEqual(ha, hb);
}

async function encryptEmailEnvelope(rawEmailBytes, metadataObj, recipientPubB64) {
  const recipientPubBytes = base64ToBytes(recipientPubB64);
  if (recipientPubBytes.byteLength !== X25519_LEN + MLKEM_LEN) {
    throw new Error("RECIPIENT_PUBLIC_KEY_B64 must be the quantum-safe key: mail_sync.py keygen");
  }

  // 1. Import the recipient's static public keys (X25519 || ML-KEM-768) and compute 4-byte keyId
  const [recipientPubKey, mlkemPubKey, pubDigest] = await Promise.all([
    crypto.subtle.importKey("raw", recipientPubBytes.subarray(0, X25519_LEN), { name: "X25519" }, false, []),
    crypto.subtle.importKey(
      "jwk", // the format that Cloudflare documents for ML-KEM
      { kty: "AKP", alg: "ML-KEM-768", pub: bytesToBase64url(recipientPubBytes.subarray(X25519_LEN)) },
      { name: "ML-KEM-768" }, false, ["encapsulateBits"]
    ),
    crypto.subtle.digest("SHA-256", recipientPubBytes),
  ]);
  const keyId = new Uint8Array(pubDigest).subarray(0, 4);

  // 2. Generate per-message ephemeral X25519 key pair and derive 256-bit shared secret
  const ephemeral = await crypto.subtle.generateKey({ name: "X25519" }, true, ["deriveBits"]);
  const ephPubBytes = new Uint8Array(await crypto.subtle.exportKey("raw", ephemeral.publicKey));
  const sharedSecret = await crypto.subtle.deriveBits(
    { name: "X25519", public: recipientPubKey },
    ephemeral.privateKey,
    256
  );

  const kem = await crypto.subtle.encapsulateBits({ name: "ML-KEM-768" }, mlkemPubKey);
  const kemCiphertext = new Uint8Array(kem.ciphertext);

  // 3. Assemble 72-byte binary header (bound as AES-GCM AAD, with the ML-KEM ciphertext behind it)
  const salt = crypto.getRandomValues(new Uint8Array(16));
  const iv = crypto.getRandomValues(new Uint8Array(12));
  const header = new Uint8Array(HEADER_LEN);
  header.set(MAGIC, 0);
  header[4] = SUITE_HYBRID;
  // bytes 5..7 remain 0x00
  header.set(keyId, 8);
  header.set(ephPubBytes, 12);
  header.set(salt, 44);
  header.set(iv, 60);

  // 4. Derive AES-256-GCM key via HKDF-SHA-256 from both secrets, bound to all public keys and suite
  const keysDigest = await crypto.subtle.digest("SHA-256", concatBytes(recipientPubBytes, kemCiphertext));
  const hkdfInfo = concatBytes( // at most 1024 bytes, hence the digest
    new TextEncoder().encode("cf-email-r2-v1"),
    header.subarray(0, 44),
    new Uint8Array(keysDigest)
  );
  const bothSecrets = concatBytes(new Uint8Array(kem.sharedKey), new Uint8Array(sharedSecret));
  const hkdfKey = await crypto.subtle.importKey("raw", bothSecrets, "HKDF", false, ["deriveKey"]);
  const aesKey = await crypto.subtle.deriveKey(
    { name: "HKDF", hash: "SHA-256", salt, info: hkdfInfo },
    hkdfKey,
    { name: "AES-GCM", length: 256 },
    false,
    ["encrypt"]
  );

  // 5. Pack plaintext: [4-byte LE meta_len][UTF-8 metadata JSON][raw RFC 5322 bytes]
  const metaBytes = new TextEncoder().encode(JSON.stringify(metadataObj));
  const metaLenBuf = new Uint8Array(4);
  new DataView(metaLenBuf.buffer).setUint32(0, metaBytes.byteLength, true);
  const plaintext = concatBytes(metaLenBuf, metaBytes, new Uint8Array(rawEmailBytes));

  // 6. Encrypt and authenticate header + payload
  const front = concatBytes(header, kemCiphertext);
  const ciphertext = new Uint8Array(
    await crypto.subtle.encrypt({ name: "AES-GCM", iv, additionalData: front }, aesKey, plaintext)
  );

  return {
    blob: concatBytes(front, ciphertext),
    keyIdHex: bytesToHex(keyId),
  };
}

export default {
  // 1. Inbound SMTP -> Encrypt with public key -> Store opaque ciphertext in R2
  async email(message, env, ctx) {
    if (message.headers.get("x-spam-status")?.startsWith("Yes")) {
      message.setReject("Message rejected by spam policy");
      return;
    }

    const rawBytes = await new Response(message.raw).arrayBuffer();
    if (rawBytes.byteLength > MAX_EMAIL_BYTES) {
      message.setReject("Message exceeds maximum accepted size");
      return;
    }

    const id = `${Date.now()}-${crypto.randomUUID()}`;
    const receivedAt = new Date().toISOString();

    // Sensitive envelope fields stay strictly inside the encrypted payload
    const sensitiveMeta = {
      from: message.from,
      to: message.to,
      subject: message.headers.get("subject") || "(no subject)",
      receivedAt,
    };

    const { blob, keyIdHex } = await encryptEmailEnvelope(
      rawBytes,
      sensitiveMeta,
      env.RECIPIENT_PUBLIC_KEY_B64
    );

    // R2 customMetadata contains zero sender/recipient/subject plaintext
    await env.INBOX_BUCKET.put(`pending/${id}.eml.enc`, blob, {
      httpMetadata: { contentType: "application/octet-stream" },
      customMetadata: {
        suite: "mlkem768-x25519-hkdf-sha256-aes256gcm",
        keyId: keyIdHex,
        receivedAt,
      },
    });

    // Optional Hybrid Push: send opaque ID only (never email headers)
    if (env.LOCAL_TUNNEL_WEBHOOK) {
      ctx.waitUntil(
        fetch(env.LOCAL_TUNNEL_WEBHOOK, {
          method: "POST",
          headers: { "X-Inbox-Secret": env.SYNC_TOKEN },
          body: JSON.stringify({ id, key: `pending/${id}.eml.enc`, keyId: keyIdHex }),
        }).catch(() => {
          /* Machine offline: encrypted blob remains safely queued in R2 */
        })
      );
    }
  },

  // 2. Local Machine Pull & Ack API
  async fetch(request, env) {
    const auth = request.headers.get("Authorization") || "";
    const expected = `Bearer ${env.SYNC_TOKEN}`;
    if (!env.SYNC_TOKEN || !(await constantTimeEqualStr(auth, expected))) {
      return new Response("Unauthorized", { status: 401 });
    }

    const url = new URL(request.url);

    if (request.method === "GET" && url.pathname === "/list") {
      const listed = await env.INBOX_BUCKET.list({
        prefix: "pending/", limit: 50, cursor: url.searchParams.get("cursor") || undefined });
      const items = listed.objects.map((o) => ({
        key: o.key,
        size: o.size,
        uploaded: o.uploaded,
      }));
      return Response.json({ items, cursor: listed.truncated ? listed.cursor : undefined });
    }

    if (request.method === "GET" && url.pathname === "/raw") {
      const key = url.searchParams.get("key") || "";
      if (!key.startsWith("pending/") || !key.endsWith(".eml.enc")) {
        return new Response("Invalid key", { status: 400 });
      }
      const obj = await env.INBOX_BUCKET.get(key);
      if (!obj) return new Response("Not found", { status: 404 });
      return new Response(obj.body, {
        headers: { "Content-Type": "application/octet-stream" },
      });
    }

    if (request.method === "DELETE" && url.pathname === "/ack") {
      const key = url.searchParams.get("key") || "";
      if (!key.startsWith("pending/") || !key.endsWith(".eml.enc")) {
        return new Response("Invalid key", { status: 400 });
      }
      await env.INBOX_BUCKET.delete(key);
      return new Response("Acked", { status: 200 });
    }

    return new Response("Not found", { status: 404 });
  },
};
