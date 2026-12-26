# Releasing

`dist/` is gitignored and stays that way. GitHub release **assets** are uploaded
to a release object, not committed to the repository — the two are separate
stores, and a repo carrying 26 MB binaries per version is a repo nobody wants to
clone.

So the shape is: bump the version, tag that commit, push both. GitHub Actions
(`.github/workflows/build.yml`) builds, tests and packages on Linux and Windows
and publishes the release. The Mac package is made on a Mac and added to it.

## 1. One version number

`project(anyeditqt VERSION x.y.z)` in the top-level `CMakeLists.txt` is the
single source. All three bundle scripts read it, the About dialog gets it
through `ANYEDIT_VERSION`, and the artifact names carry it. Bump it there and
nowhere else. The workflow refuses a tag that does not match it.

## 2. Tag and push

```bash
git commit -am "v0.1.1"
git tag -a v0.1.1 -m "v0.1.1"
git push --atomic origin main v0.1.1
```

`--atomic` pushes the commit and the tag together. The run for `main` sees the
commit is tagged and stands down; the tag's run builds and publishes, so the
release is built once.

**The tag is the corresponding source.** GPLv3 section 6 requires offering the
source the binaries were built from, and GitHub attaches "Source code (zip/
tar.gz)" to every release from the tag.

## 3. What CI does

| Runner        | Qt     | Tests          | Package                             |
|---------------|--------|----------------|-------------------------------------|
| ubuntu-22.04  | 6.10.3 | cmake + ctest  | `bundle-linux.sh` -> `.tar.gz`      |
| windows-2022  | 6.10.3 | Ninja + ctest  | `bundle-windows.bat --zip` -> `.zip`|

Each bundle script writes a matching `.sha256` with a bare filename inside, so
`sha256sum -c` works wherever the pair is downloaded to. Each smoke-tests its
own package with `anyedit --check`, and each refuses to package without
`LICENSE`, `THIRD_PARTY_NOTICES.md` and `licenses/`: conveying those with a
binary is a GPLv3 and LGPLv3 obligation, and a non-compliant package looks
exactly like a compliant one.

Pushes to `main` and pull requests run the same build and keep the packages as
workflow artifacts without publishing. Actions → build → Run workflow does the
same on demand.

The release body is GitHub's generated notes. Edit it afterwards with the
platform/Qt line and the first-launch notes below.

**Asset names cannot be changed once anyone has linked one.** They are
`anyedit-<version>-<os>-<arch>.<ext>` across all three platforms; keep it.

### macOS, by hand

CI does not build macOS: GitHub often had no arm64 Mac free, and a job that never
started held up the release. The bundle script does not run the tests, so the
`cmake` and `ctest` lines do. The last one needs the release to exist, so wait for
the tag's run to publish it.

```bash
git fetch --tags && git checkout v<ver>
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DBUILD_WIDGET=ON -DBUILD_PROBES=ON -DACED_BUILD_TESTS=ON -DCMAKE_PREFIX_PATH=~/Qt/6.10.3/macos
cmake --build build --parallel && ctest --test-dir build --output-on-failure
./scripts/bundle-mac.sh --qt ~/Qt/6.10.3/macos --zip
gh release upload v<ver> dist/anyedit-<ver>-macos-arm64.zip dist/anyedit-<ver>-macos-arm64.zip.sha256
```

### The rest by hand

The other scripts run locally too, e.g. when CI is down, and the Mac one also
makes a `.dmg`:

```bash
./scripts/bundle-linux.sh              # dist/anyedit-<ver>-linux-x86_64.tar.gz
./scripts/bundle-mac.sh --dmg          # dist/anyedit-<ver>-macos-arm64.dmg
scripts\bundle-windows.bat --zip       # dist\anyedit-<ver>-windows-x64.zip
gh release upload v<ver> dist/<file> dist/<file>.sha256
```

## 4. What users hit on first launch

Both of these are consequences of shipping unsigned binaries, they are not bugs,
and neither error message says anything useful about the cause. Put the
workarounds in the release notes rather than in an issue tracker later.

**macOS.** A downloaded `.zip` or `.dmg` is quarantined, and an unsigned, un-notarized app
is refused with *"AnyEdit is damaged and can't be opened"* — which is a lie, and
reads as a corrupt download. Either right-click the app and choose Open (which
offers an override the double-click path does not), or:

```bash
xattr -dr com.apple.quarantine /Applications/AnyEdit.app
```

Signing needs a paid Apple Developer account; notarization needs that plus an
upload step. Worth doing if this gets an audience, not before.

**Windows.** SmartScreen shows *"Windows protected your PC"* for an unsigned
executable with no download reputation. More info → Run anyway. A code-signing
certificate removes it; reputation also accrues on its own with downloads.

**Linux.** Nothing. Untar and run `anyedit/bin/anyedit`. The launcher sets the
library path so the bundled Qt is used rather than any system copy.

## 5. Release notes

Keep them about what changed and what is not there yet. The gap list in
`README.md` ("Not there yet") is honest and should stay that way in the notes: IME preedit,
multi-cursor, word-wise Ctrl+arrow, bracket matching, xml/html folding,
multi-line search, and detecting that a file changed on disk.

State the platform each artifact was built on and the Qt version it carries.
"macOS 15, arm64, Qt 6.10.3" answers the first question anyone opening an issue
will be asked.