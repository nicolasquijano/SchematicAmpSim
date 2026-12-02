# Releasing

## Versions

[Semantic Versioning](https://semver.org/): `MAJOR.MINOR.PATCH`, with a `-beta` suffix while the saved-project format may still change.

| Change | Bumps | Example |
|---|---|---|
| Fixes, small adjustments, no new parameters | PATCH | 0.1.0-beta -> 0.1.1-beta |
| A new amp, effect or page; new parameters | MINOR | 0.1.1-beta -> 0.2.0-beta |
| The first version that promises compatibility | MAJOR 1, no suffix | 0.x-beta -> 1.0.0 |
| After 1.0: a change that breaks saved projects | MAJOR | 1.4.0 -> 2.0.0 |

The version is written in **one place**: `VERSION` and `SAS_VERSION_SUFFIX` at the top of `CMakeLists.txt`. CMake generates
`sas/version_info.h` from it; the engine (`sas::engineVersion()`), the VST3 and the footer of the editor all read that. `package.ps1` reads the
same lines for the file names and the installer.

Git tags are `v<version>` (for example `v0.1.0-beta`). A `-beta` version is published on GitHub as a pre-release.

### Compatibility of saved projects (what a DAW project stores)

A host stores every parameter by its **id** and its value. From 1.0 on, and as far as possible before:

- never rename or remove a parameter id, and never reuse one for something else;
- a choice parameter keeps the order of its entries: new entries are only appended (Quality, Cabinet and the tube types already work this way);
- the meaning of a value does not change (a 0..10 knob stays a 0..10 knob);
- new parameters need a default that leaves the sound as it was (the stereo, the compressor and the tuner are all off by default);
- the project state also carries the impulse responses (`irData`, `irDataB`): keep reading those keys.

If something has to break, bump MAJOR (or MINOR while 0.x) and say so in the changelog.

### The amp list

Projects and automation name an amp by its index in the `amp` choice list, so no index may move:

- indexes 0 to 32 are the 33 factory amps of 0.9.0-beta, in their `order`;
- indexes 33 to 40 are the eight user slots ("User amp 1" to "User amp 8"), for good (`SasProcessor::kUserSlotFirst`);
- a factory amp added later goes AFTER the slots (index 41 on), in its `order`, whatever that `order` is: give it an `order` higher
  than every amp before it, so the next one lands after it too. `SasProcessor::ampLayout` builds the list; the editor's amp list sorts
  by name and group, so the player never sees this order.
- never remove a factory amp: `ampLayout` refuses to start without every amp of 0.9.0-beta (the test "user amp slots sit after the
  factory amps and leave their indexes alone" names them).

### Released blocks of the Amp Builder

A block (`blocks/<kind>/<id>[@<version>]`: `block.json`, `fragment.net`, `tile.svg` and any other file there, such as an input load) is frozen once released: user
amps in projects and in My amps name it by kind, id and version and must sound the same. To change one, add a new version folder; never
edit a released one. The test "released blocks never change" holds a hash of every block's files and fails when one changes.

## Steps of a release

1. **Prepare**: the working tree is clean (`git status`), the tests pass (`build.cmd test`).
2. **Version**: edit `VERSION` (and `SAS_VERSION_SUFFIX`) in `CMakeLists.txt`.
3. **Changelog**: in `CHANGELOG.md` add a section `## [x.y.z] - YYYY-MM-DD` with what changed (Added, Changed, Fixed, Known limitations), and the
   link at the bottom of the file.
4. **Commit**: `git commit -am "Release x.y.z"`.
5. **Package**: `package.cmd` builds, runs the tests and writes `dist\`: the zip of the VST3 bundle, the installer (when Inno Setup 6 or 7 is
   installed) and `SHA256SUMS.txt`. Try the installer on a machine or in a DAW that does not have the plugin yet.
6. **Tag**: `git tag -a vx.y.z -m "Schematic Amp Sim x.y.z"`.
7. **Push**: `git push origin master --tags`.
8. **GitHub release** (Releases > Draft a new release): choose the tag, title `Schematic Amp Sim x.y.z`, paste the changelog section as the notes,
   attach the files of `dist\`, tick "pre-release" while the version has the `-beta` suffix.

## Do not commit

Build output (`build/`, `build-*/`, `dist/`) and the dependencies fetched into `third_party/` are in `.gitignore`. Check `git status` before
`git add -A`: an experiment folder at the top of the tree is the usual way a few hundred megabytes end up in the history.

## The installer

`installer/schematic-amp-sim.iss` (Inno Setup 6 or 7) has two components, chosen on the "Select Components" page (full, VST3 only, standalone only, custom):
the **VST3 plug-in** and the **standalone application** (in Program Files, with a Start menu entry). The uninstaller, the licence and the README (English and
Spanish) go to the application folder, never inside the VST3 folder. The plug-in bundle goes into the VST3 folder: for all users
(`C:\Program Files\Common Files\VST3\Schematic Amp Sim.vst3`, needs an administrator) or only for the current user
(`%LOCALAPPDATA%\Programs\Common\VST3\Schematic Amp Sim.vst3`, no administrator); the setup asks which. It shows the license and registers an
uninstaller. The `AppId` GUID in it identifies the product so that a newer installer replaces the older install: never change it. The installer
is not code-signed, so Windows SmartScreen may warn when it is run for the first time.

To test it without touching your plugin folder: `SchematicAmpSim-<version>-win64-setup.exe /VERYSILENT /CURRENTUSER /DIR="C:\temp\test.vst3"`, then run
the `unins000.exe` it leaves there.

## AAX (Pro Tools)

The build is ready but off by default, because Avid's AAX SDK cannot be redistributed or fetched by CMake:

1. Create a free developer account at Avid (developer.avid.com) and download the AAX SDK.
2. Configure with its path: `cmake --preset release -DSAS_AAX_SDK_DIR=C:/path/to/AAX_SDK` (the build then also makes `Schematic Amp Sim.aaxplugin`).
3. Pro Tools only loads **signed** plug-ins (a development build loads only in Pro Tools Developer). Signing needs Avid's PACE
   account (iLok, wraptool) and the signing id they give you.
4. Test in Pro Tools (Windows and macOS) before publishing: it has not been tried in Pro Tools yet. Sign and publish the AAX
   build by hand; the CI does not build it (there is no SDK there).

## Continuous integration and the automatic draft

Two workflows live in `.github/workflows/`:

- **`ci.yml`** runs on every push to master and every pull request: it builds and runs the tests on Windows (MSVC), on Linux (GCC, Ubuntu) and on macOS (clang, universal
  arm64 + x86_64, VST3 and Audio Unit), and attaches the packages to the run as artifacts.
- **`release.yml`** runs when a tag `v*` is pushed (step 7 above): it builds both platforms, packages them and creates a **draft** release with the
  Windows installer and zip, the macOS zip, the Linux tarball (`package-linux.sh`), the checksums and the changelog section of that version as notes. A tag with a `-` in it
  (`-beta`) is marked as a pre-release. Read the draft, try the files, then publish it by hand. The manual steps above still work without it.

Neither workflow has run yet on GitHub: the first run may need small fixes (paths on the runners, a missing tool).

## macOS

The macOS build is a universal binary (Apple Silicon and Intel, macOS 11 or later): `Schematic Amp Sim.vst3` and the Audio Unit
`Schematic Amp Sim.component`, packaged by `package-macos.sh` into `dist/SchematicAmpSim-<version>-macos-universal.zip` with an `INSTALL.txt`.

- The bundles only get an **ad-hoc signature**. Apple Silicon refuses unsigned code, but an ad-hoc signature is not what Gatekeeper wants for a
  download: users must remove the quarantine mark (`xattr -dr com.apple.quarantine <bundle>`, the INSTALL.txt says how).
- To remove that step the bundles need a **Developer ID signature and Apple notarization**, which requires an Apple Developer account (99 USD a year).
  Once there is one: store the certificate and the notarization credentials as GitHub secrets, and add `codesign --options runtime`, `notarytool submit`
  and `stapler staple` to `package-macos.sh` / the macOS jobs, and ship a `.pkg` or `.dmg` instead of a zip.
- `-ffp-contract=off` is set for clang and gcc in `CMakeLists.txt`: without it clang on Apple Silicon fuses multiplications and additions and the
  numerical parity with the MSVC build (and the Rust reference) is lost.
- Nobody has listened to the macOS build yet. Before announcing it: load it in Logic (the Audio Unit, `auval -v aufx Sas1 Nico`) and in one VST3 host.

