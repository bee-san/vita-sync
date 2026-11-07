# Vita Sync

A PS Vita app that uploads the reading history of [Rubi for Vita](https://github.com/bee-san/Rubi_for_vita)
(`ux0:data/VitaJPOverlay/history.csv`) to an S3 bucket: **Backblaze B2**, AWS S3, Cloudflare R2, Wasabi,
DigitalOcean Spaces, MinIO or any other S3-compatible store. Title ID `VSYN00011` (the background
app is `VSYN00012`).

It is [rubi-drive-sync](https://github.com/mattias/rubi-drive-sync) with S3 in place of Google Drive, and it
keeps uploading in the background: open it once and it uploads beside your games until you close its
LiveArea.

## Use

1. Install `vita_sync.vpk` with VitaShell.
2. Start **Vita Sync** once. It writes `ux0:data/VitaSync/config.ini` and says what is missing.
3. Fill in `config.ini` on a PC (VitaShell's FTP or USB mode); see [Backblaze B2](#backblaze-b2) below.
   [`config.example.ini`](config.example.ini) is the same file.
4. Start Vita Sync again. It uploads `history.csv` if it changed since the last upload, then starts the
   **background sync**. **×** syncs again, **△** uploads anyway, **○** quits.

Leave Vita Sync's LiveArea open (press PS and start your game as usual): the background sync keeps
running beside the game. It checks the file every minute and uploads it once it has not changed for a
minute, or at least every 10 minutes while you keep reading. If an upload fails, the Vita shows a
notification; open Vita Sync to see why.

The background sync stops when:

- you close (peel off) Vita Sync's LiveArea,
- a game that needs extended memory starts (the system ends background apps then),
- the Vita restarts.

Open Vita Sync again to restart it. It keeps the Vita awake only while an upload runs. To turn it off,
set `background = off` in `config.ini`.

### Why a background app and not a plugin

A taiHEN plugin under `*main` would start by itself at boot, but it lives in SceShell's memory, and
SceShell has almost nothing to spare while a game runs: 28-98 KiB free, measured in Rubi's
[vita-memory.md](https://github.com/bee-san/Rubi_for_vita/blob/main/docs/vita-memory.md). Rubi took its own
network and TLS code out of SceShell for that reason. TLS for an upload needs about 1 MB here, so this
uses a background application (`eboot2.bin`, started with `sceBgAppUtilStartBgApp`) instead. It has a
process and a 4 MiB budget of its own, and takes nothing from SceShell or the game. This follows
GrapheneCt's [BGFTP](https://github.com/GrapheneCt/BGFTP).

## Backblaze B2

1. **Buckets → Create a Bucket**: private. Note the **Endpoint** on the bucket's card, for example
   `s3.us-west-004.backblazeb2.com`.
2. **Lifecycle Settings**: B2 keeps every version of a file by default and each upload is a new version,
   so choose **Keep only the last version of the file**.
3. **Application Keys → Add a New Application Key**: allow access to this bucket only, Read and Write.
   Copy the **keyID** and the **applicationKey** (shown once).
4. `config.ini`:

   ```ini
   endpoint = s3.us-west-004.backblazeb2.com
   bucket = my-vita-bucket
   access_key_id = 004a1b2c3d4e5f60000000001
   secret_access_key = K004abcdefghijklmnopqrstuvwxyzABC
   key = vita/rubi-history.csv
   ```

The region comes from the endpoint (`us-west-004` here). For other providers, set `endpoint`, and
`region` if the endpoint does not contain it (Backblaze and AWS endpoints do; R2 uses `auto`). AWS gets
virtual-hosted addressing (`bucket.endpoint`) by default. Every setting is explained in
[`config.example.ini`](config.example.ini).

The key is stored in plain text on the memory card, as rubi-drive-sync's Google token is. Use a key
limited to this one bucket.

### Building a bucket into the app

To make a VPK that works right after install, with no `config.ini`, copy `src/builtin.h.example` to
`src/builtin.h` (git ignores it), fill in the endpoint, bucket, keyID and applicationKey, and build. A
`config.ini` can still override any setting that is not left empty. The key can be read out of the
VPK, so share such a VPK only with people you would give the key to.

## What the app keeps on the Vita

`ux0:data/VitaSync/`:

| File | What |
|---|---|
| `config.ini` | Your settings and key |
| `state.txt` | Size, time and MD5 of the file at the last upload, and where it went; delete it to upload again |
| `app.log` | What the app's screen showed during the last run |
| `bg.log` | The background sync's log, with times in UTC (64 KB, then `bg.log.old`) |

## How it uploads

- One signed `PUT` (AWS Signature Version 4) of the whole file, overwriting the same object each time.
  `history.csv` is a few MB, well under S3's 5 GB limit for one PUT.
- The file is read twice: once to hash it (SHA-256 for the signature, MD5 for `Content-MD5`) and once
  to send the same bytes. Rubi only appends to `history.csv`, except that it may rewrite its last line
  within 750 ms. If the file changes between the two reads, the server refuses the body, nothing
  partial is stored, and the next sync sends it again.
- The background sync waits for the file to settle (`settle_seconds`) so it does not upload in the
  middle of an append, but uploads at least every `max_wait_seconds` while you read.
- If the Vita's clock is more than 5 minutes off, it uses the time from the server's answer and tries
  again. S3 refuses requests that are more than 15 minutes off.
- TLS 1.2 with Mbed TLS. The roots of the common S3 hosts are built in (`src/roots.h`; Let's Encrypt
  for Backblaze, Amazon, DigiCert, Google Trust Services, SSL.com, Sectigo). For a self-hosted server, put
  its root in a PEM file and set `ca_file`.

## Build

Needs [VitaSDK](https://vitasdk.org) (with `VITASDK` set) and Mbed TLS 3.6.7, which
`tools/get_mbedtls.sh` downloads into `third_party/` and checks against its SHA-256.

```sh
tools/get_mbedtls.sh
cmake -S . -B build-vita && cmake --build build-vita     # -> build-vita/vita_sync.vpk
```

The VPK holds `eboot.bin` (the app), `eboot2.bin` with `sce_sys/param2.sfo` (the background app), and
the LiveArea images (`tools/make_images.py`). Both SFOs come from `tools/make_sfo.py`, which writes
Sony's field sizes (it reproduces BGFTP's SFOs byte for byte). `vita-mksfoex -e` writes smaller
`TITLE`, `STITLE` and `CONTENT_ID` fields, and the Vita refused a VPK with such a `param2.sfo` with
`0x80101104`. `tools/dump_sfo.py` prints an SFO's keys.

### Linux test build

The same sync code (SigV4, HTTP, TLS, the background loop) builds on Linux:

```sh
cmake -S . -B build-host -DHOST_BUILD=ON && cmake --build build-host
build-host/vitasync_host --selftest           # AWS's SigV4 test vectors, snprintf, dates, ini
build-host/vitasync_host --data DIR [--force] # one sync with DIR/config.ini (source = a local file)
build-host/vitasync_host --data DIR --watch   # the background loop; Ctrl+C stops it
```

`VS_CLOCK_OFFSET=3600` skews its clock to test the clock correction; `VS_MEMSTATS=1` prints Mbed TLS's
peak heap. For a local S3 server with TLS, [Versity Gateway](https://github.com/versity/versitygw) works:

```sh
podman run -d -p 127.0.0.1:19000:7070 -v $PWD/certs:/certs -v $PWD/data:/data docker.io/versity/versitygw \
  --access KEY --secret SECRET --cert /certs/public.crt --key /certs/private.key posix /data
```

with `endpoint = localhost:19000` and `ca_file` set to the CA that signed `public.crt`.

## Tested

On Linux, with the host build:

- AWS's published SigV4 test vectors (GET object, PUT object, GET lifecycle).
- Uploads to a Versity Gateway over TLS, which checks every signature: 3.9 MB files, a key with a space,
  an empty file, "no change", `--force`, a 60-minute clock skew corrected from the server's `Date`, and the
  errors for a wrong secret, a wrong key ID, a missing bucket, an untrusted certificate, an `http://`
  endpoint and a server that is down. The stored file's MD5 matched each time.
- The background loop: it waits for the file to settle, uploads at most every `max_wait_seconds` while
  the file keeps changing, backs off after a failure and notifies once.
- TLS with the built-in roots against Backblaze B2 (us-west-004, eu-central-003), AWS S3, Wasabi,
  DigitalOcean Spaces and Google Cloud Storage. With a made-up key, each server parsed the signed request
  and refused only the key.
- Mbed TLS's heap peaks at about 95 KB per sync (on 64-bit Linux).

On a Vita: the VPK installs through the system's own installer (as VitaShell's does), both as a new
install and as an update. Not yet run on a console: the app, the background app (does
`sceBgAppUtilStartBgApp` start a VitaSDK-built `eboot2.bin`, and is 4 MiB enough), the notification
and Wi-Fi speed.

## Credits and licenses

- `src/http.c`, `src/tls.c` and the app's structure come from
  [rubi-drive-sync](https://github.com/mattias/rubi-drive-sync) by mattias, MIT
  ([licenses/rubi-drive-sync-MIT.txt](licenses/rubi-drive-sync-MIT.txt)).
- `src/debugScreen*.c/h` come from VitaSDK's samples; `src/debugScreenFont.c` from PSPSDK (BSD, see its
  header).
- Mbed TLS, which the build downloads, is Apache-2.0.
- The background app's setup follows GrapheneCt's BGFTP (MIT).
