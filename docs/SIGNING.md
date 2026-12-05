# Code signing

How OpenMix's Windows installer and Android app can be signed, and why it
matters. Nothing here is set up yet: the releases up to 0.2.0 are unsigned,
built on a personal PC.

## Why it matters

The unsigned installer is the first thing every Windows user meets:

- **SmartScreen** says "Windows protected your PC" with "Unknown publisher".
  For an unsigned file, SmartScreen's reputation is tied to the file's hash,
  so it starts from zero at every release.
- **Smart App Control**, when it is on, blocks unsigned apps with no
  "Run anyway".
- Antivirus heuristics flag unsigned installers more often.
- Nobody can tell the real installer from a tampered copy posted elsewhere.

A signature shows a named publisher right away and proves the file wasn't
modified. SmartScreen reputation then builds up on the certificate, release
after release: the warning fades as people download, it doesn't vanish on day
one. Submitting each release to Microsoft
(<https://www.microsoft.com/en-us/wdsi/filesubmission>, as a software
developer) speeds this up.

Until releases are signed:

- the README asks users to compare the installer's SHA-256 with the one
  GitHub shows next to each release asset; also put it in the release notes;
- turn on immutable releases in the repository settings, so a published
  release can't be swapped.

## Option 1 — free: SignPath Foundation

[SignPath Foundation](https://signpath.org) provides free code signing
certificates to open-source projects; the signing itself runs on SignPath.io.
Read the current terms on signpath.org before applying. In short:

- the project has an OSI-approved licence (MIT: yes) and no proprietary code;
- releases are built by a public CI system (for example GitHub Actions) from
  the public repository, so SignPath can verify where each file comes from:
  no more installers built on a personal PC;
- the README has a "Code signing policy" section (template below) and the
  project has a privacy policy ([PRIVACY.md](../PRIVACY.md));
- everyone with commit or approval rights uses multi-factor authentication;
- the software must not harm its users' privacy or security, and every
  release is approved by hand in SignPath;
- acceptance is at SignPath Foundation's discretion, and they may want a
  project with some track record first: keep option 2 as a fallback.

Windows then shows **SignPath Foundation** as the publisher, not OpenMix.

Steps:

1. Set up the release workflow below, producing unsigned files.
2. Add the code signing policy to README.md and README.fr.md.
3. Apply on signpath.org.
4. Once accepted, create in SignPath the project, an artifact configuration
   (which files to sign: OpenMix.exe and openmix_vsthost.node, then the
   setup), a signing policy and the GitHub connector, and store the API token
   as a repository secret.
5. Sign each release in two stages (see "electron-builder" below).

Code signing policy, to paste into the README once accepted (adapt it to
SignPath's current template):

```markdown
## Code signing policy

Free code signing provided by [SignPath.io](https://about.signpath.io),
certificate by [SignPath Foundation](https://signpath.org).

- Committers and reviewers: [blackmagic42](https://github.com/blackmagic42)
- Approvers: [blackmagic42](https://github.com/blackmagic42)

Privacy policy: see [PRIVACY.md](PRIVACY.md). This program will not transfer
any information to other networked systems unless specifically requested by
the user or the person installing or operating it.
```

That last sentence has to stay true: any automatic network access (an update
check, for example) must be something the user turned on. The phone-console
server, which answers devices on the local network as soon as OpenMix
starts, is worth naming in the policy too (PRIVACY.md describes it).

## Option 2 — paid, individual: Certum Open Source Code Signing

Certum sells low-cost code signing certificates to individual open-source
developers, with the key in the cloud (SimplySign) or on a smart card.

- The certificate carries your legal name: Windows shows something like
  "Open Source Developer, _your full name_" as the publisher, in every signed
  file. Decide whether you want your name to be public.
- Identity check with an ID document, renewal every year.
- SimplySign asks for a one-time code from a phone app: you sign on your own
  PC right after building, not in unattended CI.

## Option 3 — Microsoft Artifact Signing (formerly Trusted Signing)

A monthly Azure service, configured through `win.azureSignOptions`. When this
was written, identity validation for individuals was limited to the United
States and Canada: check before choosing it.

## electron-builder (package.json → "build")

### Now, without a certificate

Still to do in package.json — these fix the file properties of the exe and
the installer:

```json
"description": "Free and open-source DJ software",
"author": { "name": "blackmagic42 (OpenMix)" },
```

- `author` as an object: a string like `"David (blackmagic42)"` is parsed
  the npm way (the part in brackets is read as a URL), so the exe's company
  name becomes "David".
- A short English `description`: the installer uses it as its file
  description.

Already done:

- `build.copyright` is "Copyright © 2026 blackmagic42 and OpenMix
  contributors", matching the LICENSE file (without it, electron-builder
  wrote "Copyright © 2026 David").
- `nsis.packElevateHelper: false` drops `resources\elevate.exe`, an unsigned
  helper that only electron-updater needs for per-machine installs (OpenMix
  installs per user and has no auto-updater).

Keep `"name": "turbo-mix"`, `build.appId` (`org.openmix.app`) and
`productName` unchanged: they decide the install folder, the upgrade
identity, and therefore the Windows Firewall rule that lets phones connect.

### Once a certificate exists

Certificate in the Windows certificate store (Certum, smart card, cloud key):

```json
"win": {
  "signtoolOptions": {
    "certificateSha1": "<certificate thumbprint>",
    "rfc3161TimeStampServer": "http://time.certum.pl"
  },
  "signExts": [".node"]
}
```

- Certificate as a `.pfx` file (CI): set the `WIN_CSC_LINK` and
  `WIN_CSC_KEY_PASSWORD` environment variables from secrets instead. Never
  commit a `.pfx`.
- Microsoft Artifact Signing: `"win": { "azureSignOptions": { "publisherName":
  …, "endpoint": …, "certificateProfileName": …, "codeSigningAccountName": … } }`
  (not combined with `signtoolOptions`).
- `signExts: [".node"]`: by default only `.exe` files are signed; this adds
  the native VST®3 host. Don't add `.dll`: Electron's DLLs come from upstream,
  and `d3dcompiler_47.dll` and `dxil.dll` are already signed by Microsoft.

With a certificate configured, `npm run dist` signs OpenMix.exe, the `.node`,
the uninstaller and the setup, with a timestamp so the signatures stay valid
after the certificate expires.

**SignPath** has no local certificate, so sign in two stages:

1. `npm run build:vst`, then `node tools/gen-notices.js --check`, then
   `npx electron-builder --win --dir --publish never` builds
   `dist/win-unpacked`; SignPath signs `OpenMix.exe` and
   `resources/app.asar.unpacked/native/vsthost/build/Release/openmix_vsthost.node`.
   Calling electron-builder directly skips the `predist` script, so the
   first two commands do its work: build the VST3 host, regenerate the
   notices, and stop on a licence outside the allowlist, on `node_modules`
   out of sync with `package-lock.json` or, in CI (`CI` set), on a committed
   `THIRD_PARTY_NOTICES.txt` that is out of date. `build/afterPack.js` then
   checks the unpacked app: LICENSE, notices and privacy files present, the
   VST3 host and its Steinberg notice present (unless `OPENMIX_NO_VST=1`),
   and no code left that starts OpenMix.exe as Node.js
   (`ELECTRON_RUN_AS_NODE`, `--js-runtimes`).
2. `npx electron-builder --win nsis --prepackaged dist/win-unpacked --publish never`
   builds the setup from the signed files; SignPath signs the setup.

In this flow the uninstaller, generated in stage 2, stays unsigned. A custom
`win.signtoolOptions.sign` hook that sends each file to SignPath would cover
it: ask SignPath whether that fits their origin verification.

### Check the result

```powershell
Get-AuthenticodeSignature .\dist\OpenMix-Setup-x.y.z.exe | Format-List Status, SignerCertificate, TimeStamperCertificate
Get-AuthenticodeSignature .\dist\win-unpacked\OpenMix.exe
Get-AuthenticodeSignature .\dist\win-unpacked\resources\app.asar.unpacked\native\vsthost\build\Release\openmix_vsthost.node
```

`Status` must be `Valid`, with the expected publisher.

## Release workflow (GitHub Actions)

SignPath requires CI builds, and a CI build ties each installer to a commit.
A sketch (pin the current major versions of the actions):

```yaml
# .github/workflows/release.yml
name: release
on:
  push:
    tags: ['v*']
permissions:
  contents: write       # draft release
  id-token: write       # build provenance
  attestations: write
jobs:
  windows:
    runs-on: windows-2022   # Visual Studio 2022 C++, CMake and git included
    steps:
      - uses: actions/checkout@v4
      - uses: actions/setup-node@v4
        with:
          node-version: 22
          cache: npm
      - run: npm ci
      # predist builds the VST3 host and runs gen-notices --check (in CI,
      # an out-of-date THIRD_PARTY_NOTICES.txt fails it); build/afterPack.js
      # then fails the build if the VST3 host, a licence or a privacy file
      # is missing, or if code still starts OpenMix.exe as Node.js. dist
      # already passes --publish never.
      - run: npm run dist
      # With SignPath: npm run build:vst and node tools/gen-notices.js
      # --check first (npx electron-builder skips predist), then the two
      # stages above, with the signing requests in between (SignPath's
      # GitHub action)
      - name: SHA-256
        shell: pwsh
        run: Get-FileHash dist/OpenMix-Setup-*.exe -Algorithm SHA256 | Format-List
      - uses: actions/attest-build-provenance@v2
        with:
          subject-path: dist/OpenMix-Setup-*.exe
```

- `--publish never` (in the `dist` scripts): on a tag build in CI,
  electron-builder otherwise publishes on its own to GitHub, which uploads
  unsigned files (or fails without a token). Upload the signed files to a
  draft release, check them, then publish it.
- Hash and attest the final, signed files: signing changes the bytes.
- The VST3 check matters: without `openmix_vsthost.node`, electron-builder
  alone would quietly build an installer without VST3 support
  (`OPENMIX_NO_VST=1` builds one on purpose).
- Anyone can then check where an installer comes from:
  `gh attestation verify OpenMix-Setup-x.y.z.exe -R blackmagic42/openmix`.

## Android app

The current `OpenMix.apk` (built locally, not in Git) is signed with the
Android **debug** key ("CN=Android Debug"), whose password is public and
which is meant for testing only. Before an APK is attached to a release:

1. **Create a release key outside the repository**, in PowerShell or cmd
   (Java's password prompts misbehave in Git Bash):

   ```powershell
   mkdir $env:USERPROFILE\keys
   keytool -genkeypair -v -keystore $env:USERPROFILE\keys\openmix-release.jks -alias openmix -keyalg RSA -keysize 4096 -validity 10000
   ```

   Keep two offline backups. If the key is lost, no update can ever be
   installed over the existing app: everyone has to uninstall and reinstall.
2. **Never commit a key**: add `*.jks`, `*.keystore` and `*.p12` to
   `.gitignore`.
3. **Bump the version** in `android-app/AndroidManifest.xml`: `versionCode`
   from 1 to 2 (then +1 at every APK change), `versionName` in step with
   OpenMix.
4. **Sign and verify** after `zipalign`:

   ```powershell
   apksigner sign --ks $env:USERPROFILE\keys\openmix-release.jks --ks-key-alias openmix --out OpenMix.apk aligned.apk
   apksigner verify --print-certs OpenMix.apk
   ```

5. **Publish** the APK with each release, with its SHA-256 and the signing
   certificate's SHA-256 fingerprint (from `apksigner verify --print-certs`)
   in the release notes and the README.

Phones with the debug-signed app uninstall it once before installing the
release-signed one; they only lose the saved PC address. Key rotation isn't
worth it, since the app was never published. If the package name
`com.turbomix.remote` should ever become an OpenMix name, this is the cheap
moment to do it, as everyone reinstalls anyway.

A build script committed to the repository (javac → d8 → aapt → zipalign →
apksigner), reading the keystore path and password from environment
variables, would make the app reproducible.

---

VST is a registered trademark of Steinberg Media Technologies GmbH.
