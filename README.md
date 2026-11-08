# Vita Sync

A PS Vita app that uploads [Rubi for Vita](https://github.com/bee-san/Rubi_for_vita) reading stats
and exported Anki decks to **Backblaze B2**, AWS S3, Cloudflare R2, Wasabi, DigitalOcean Spaces,
MinIO, or another S3-compatible store. Title ID: `VSYN00011`.

**Uploads run when you open Vita Sync.** Each launch checks stats and completed Rubi deck exports
once. There is no background uploader, timer, notification service, or background executable.
After the pass finishes, the app waits for a button press.

## Install and use

1. Install the latest release's `vita_sync.vpk` with VitaShell. It updates the existing Vita Sync app.
2. Open **Vita Sync**. On first use, it creates `ux0:data/VitaSync/config.ini` and reports missing settings.
3. Fill in `config.ini` with VitaShell's FTP or USB mode; see [Backblaze B2](#backblaze-b2).
   Existing settings and upload records remain on the memory card when you update.
4. Open Vita Sync when you want to upload. **×** runs another pass, **△** uploads all eligible files
   again, and **○** cancels an upload or quits from the menu.

You can close the app or return to your game after the upload pass. Failed files are checked again
the next time you open the app or press **×**. Old `background`, `poll_seconds`, `settle_seconds`, and
`max_wait_seconds` settings are ignored, even if enabled. If the previous version is still open,
close its LiveArea before installing the update.

### Stats and Anki decks

- Stats: `ux0:data/VitaJPOverlay/history.csv`, uploaded to the existing configured `key`.
- Decks: completed Rubi exports directly inside `ux0:data/VitaJPOverlay/anki/`, with names following
  `YYYY-MM-DD_HHMMSS[-all]-Ncard[s][-k].apkg`.
- Each deck uploads whole, including its packaged screenshots and media. Temporary `.apkg.tmp`
  files, queued cards, imported collections, subdirectories, and symbolic links are excluded.
  Export cards in Rubi first; Vita Sync uploads completed packages.
- Decks go beside the stats in an `anki/` folder. For example, `key = vita/rubi-history.csv` sends
  decks to `vita/anki/<original-filename>.apkg`. The default `key = rubi-history.csv` uses `anki/`.
  Set `anki_prefix` to choose another folder in the bucket.
- Each file has its own upload record. Unchanged files are skipped, successful files stay recorded
  if another upload fails, and missing stats do not prevent available decks from uploading.
  A missing or empty Anki export folder is normal.

## Backblaze B2

1. **Buckets → Create a Bucket**: private. Note its endpoint, for example
   `s3.us-west-004.backblazeb2.com`.
2. **Lifecycle Settings**: choose **Keep only the last version of the file** if you do not want B2
   to retain older versions of stats and changed exports.
3. **Application Keys → Add a New Application Key**: restrict access to this bucket and allow uploads.
   Copy the **keyID** and **applicationKey**.
4. In `ux0:data/VitaSync/config.ini`:

   ```ini
   endpoint = s3.us-west-004.backblazeb2.com
   bucket = my-vita-bucket
   access_key_id = YOUR_KEY_ID
   secret_access_key = YOUR_APPLICATION_KEY
   key = vita/rubi-history.csv
   ```

The region is derived from Backblaze and AWS endpoints. Other providers may need `region` set
explicitly; R2 uses `auto`. AWS uses virtual-hosted addressing when possible. See
[`config.example.ini`](config.example.ini) for all settings.

Credentials are stored in plain text on the memory card. Use an application key restricted to the
destination bucket and covering both the stats key and Anki prefix.

### Building a bucket into the app

For a private preconfigured build, copy `src/builtin.h.example` to ignored `src/builtin.h`, fill it in,
and build. Nonempty `config.ini` values override built-in settings. Credentials can be extracted
from such a VPK, so distribute it only to people who should have them. Standard releases do not
embed credentials.

## Files on the Vita

`ux0:data/VitaSync/` contains:

| File | Purpose |
|---|---|
| `config.ini` | Destination settings and credentials |
| `state.txt` | Last successful stats upload |
| `state-*.txt` | Independent upload record for each exported deck and destination |
| `app.log` | The app's output during the last upload pass |

Deleting upload records makes the corresponding files upload again. Old `bg.log` files are unused.

## How uploads work

Each changed file uses one signed `PUT` (AWS Signature Version 4), streamed with bounded memory.
It is read first for its SHA-256 signature and `Content-MD5`, then read again while sending. If bytes
change between reads, the server's integrity check rejects the upload. The next opening can retry.
Individual files must fit the provider's single-PUT limit (normally 5 GB).

Transient failures have bounded retries during the foreground pass. If the Vita clock is more than
five minutes off, the app can retry using the server's `Date`. TLS 1.2 uses Mbed TLS 3.6.7 and built-in
root certificates for common S3 providers. A self-hosted server can supply `ca_file`.

## Build

Requires [VitaSDK](https://vitasdk.org), `VITASDK` set, and Mbed TLS 3.6.7. The download script
checks the source archive's SHA-256.

```sh
tools/get_mbedtls.sh
cmake -S . -B build-vita
cmake --build build-vita --parallel
# build-vita/vita_sync.vpk
```

The VPK contains one foreground `eboot.bin`, its `sce_sys/param.sfo`, and LiveArea assets. It has no
`eboot2.bin` or `param2.sfo`. The existing title ID and content ID are retained for updates. The SFO
generator preserves Sony's expected field sizes. `tools/check_vpk.py` verifies foreground metadata.

### Linux verification

```sh
tools/get_mbedtls.sh
cmake -S . -B build-host -DHOST_BUILD=ON
cmake --build build-host --parallel
build-host/vitasync_host --selftest
python3 tools/test_sync.py build-host/vitasync_host
build-host/vitasync_host --data DIR [--force]
```

Integration tests use a local HTTPS S3 server to check signatures and payload hashes, file selection,
independent upload records, and retry behavior. They require Python 3 and OpenSSL.
`VS_CLOCK_OFFSET=3600` skews the host clock; `VS_MEMSTATS=1` reports TLS peak heap usage.

GitHub Actions runs host checks, builds the VPK using a pinned VitaSDK image, checks its contents,
and publishes a versioned release with SHA-256 checksums. Installation and actual Vita Wi-Fi
behavior still need verification on hardware.

## Credits and licenses

- S3 uploads replace Google Drive in [rubi-drive-sync](https://github.com/mattias/rubi-drive-sync)
  by mattias. `src/http.c`, `src/tls.c`, and the app structure derive from that MIT project;
  see [licenses/rubi-drive-sync-MIT.txt](licenses/rubi-drive-sync-MIT.txt).
- `src/debugScreen*.c/h` derive from VitaSDK samples; `src/debugScreenFont.c` derives from PSPSDK
  (BSD; see its header).
- Mbed TLS is Apache-2.0.
- The previous background implementation followed GrapheneCt's BGFTP (MIT).
