# Release archives

Committed on purpose: `dist/` and `build/` are ignored, so a GitHub tag or source
archive built from this repository contains **no binaries**. These are the ready-to-use
archives for the tag, so the files exist in the tree as well as on the release page.

| file | contents |
| --- | --- |
| `MelScope-1.4.1-win64.zip` | the standalone **and** the CLAP and VST3 plug-ins, plus README and licences |
| `MelScope-1.4.1-standalone-win64.zip` | the standalone alone (`MelScope.exe`), for people who only want the app |

Rebuild the archives from the current binaries with `tools`-less means: run `build.ps1`,
then repack `dist\MelScope.exe`, `dist\MelScope.clap` and the `dist\MelScope.vst3`
folder as above, and copy them here.