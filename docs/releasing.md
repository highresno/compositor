# Releasing and automatic updates

The app checks an update feed once a day (Help › Check for Updates Automatically) and on demand (Help › Check for
Updates…). The feed is a Sparkle-style appcast, the same format the original Mac app uses, so one feed can list every
platform's download.

## Turning updates on

Set `updateFeed` in `resources/brand/brand.json` to the feed's HTTPS address. While it is empty, the menu says
updates aren't set up for this build and nothing is fetched. The feed must be readable without signing in (a private
GitHub repository's raw files are not), so host it on a public release page, a website or a storage bucket.

## Making a release

1. Raise `VERSION` in `project(compositor VERSION x.y.z ...)` in `CMakeLists.txt`. The app compares this number with
   the feed's `sparkle:version`.
2. Push to `main`. The Windows build uploads two artifacts: the portable folder and the installer
   (`<Name>-<version>-setup.exe`), with `enclosure.txt` beside it giving the installer's size and SHA-256.
3. Upload the installer where the feed can point to it (for example a GitHub release in a public repository).
4. Add an item to the feed:

```xml
<?xml version="1.0" encoding="utf-8"?>
<rss version="2.0" xmlns:sparkle="http://www.andymatuschak.org/xml-namespaces/sparkle">
  <channel>
    <item>
      <title>Version 0.2.0</title>
      <sparkle:version>0.2.0</sparkle:version>
      <sparkle:shortVersionString>0.2.0</sparkle:shortVersionString>
      <changes>Faster brush strokes on large canvases
New Split Channels command</changes>
      <enclosure url="https://example.com/Compositor-0.2.0-setup.exe" length="123456789"
                 sparkle:os="windows" sparkle:sha256="<64 hex digits from enclosure.txt>" type="application/octet-stream"/>
    </item>
  </channel>
</rss>
```

`<changes>` is plain text, one change a line; the update window lists it. Items for other systems use
`sparkle:os="linux"` (or `macos`); each copy of the app only looks at its own.

## What the app checks before installing

- The download comes from an `https` address and has exactly the feed's `length` and `sha256`.
- On Windows, the installer is signed with a certificate Windows trusts, and by the same publisher as the running
  copy when that copy is signed. An unsigned installer is never run by the updater (people can still install it by
  hand).
- The installer then runs with `/SILENT`, closes the running copy and opens the new one.

On Linux the update is downloaded and its folder opened, for the system's own package tools.

## Code signing (Windows)

Store a code-signing certificate as repository secrets:

- `WINDOWS_CERTIFICATE`: the `.pfx` file, base64-encoded (`base64 -w0 cert.pfx`).
- `WINDOWS_CERTIFICATE_PASSWORD`: its password.

With them set, CI signs `PhotoEditor.exe` and the installer (SHA-256, timestamped). Without them it builds unsigned,
and Windows SmartScreen warns on first launch. An EV or Azure Trusted Signing certificate clears SmartScreen at once;
an ordinary OV one builds reputation over time.
