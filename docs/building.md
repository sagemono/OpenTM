# Building

Needs a C++20 compiler, CMake 3.25 or newer, and Qt 6.2 or newer. Catch2 3 is needed only for the tests, and CMake fetches it when the system has no compatible copy.

## Windows

Dependencies come from vcpkg, declared in `vcpkg.json` and fetched on first configure. Set `VCPKG_ROOT` first.

```powershell
cmake --preset msvc-debug
cmake --build --preset msvc-debug
ctest --preset msvc-debug
```

`build.bat` wraps configure, build, test, deploy and run in one step - `build.bat release run` builds Release and launches the GUI. Presets are also provided for the Visual Studio generator (`vs2022`), which does not need a Developer shell.

`vcpkg.json` sets `default-features: false` on `qtbase`, so every Qt feature the project uses has to be listed explicitly - including ones Qt normally enables itself. The icons are SVG files, which need the `qtsvg` port.

### Without vcpkg

vcpkg builds Qt from source, which takes the better part of an hour the first time. If you already have a Qt from the official installer, `msvc-release-prebuilt-qt` skips vcpkg entirely and takes Qt from `CMAKE_PREFIX_PATH` instead - Catch2 and capstone are fetched by CMake, so there is nothing else vcpkg was providing.

```powershell
cmake --preset msvc-release-prebuilt-qt -DCMAKE_PREFIX_PATH=C:/Qt/6.8.3/msvc2022_64
cmake --build --preset msvc-release-prebuilt-qt
ctest --preset msvc-release-prebuilt-qt
```

This is also what CI uses, so Windows release builds never wait on a Qt compile. Note that you do not need a Windows machine to produce Windows builds at all - GitHub builds and packages them, see [Packages from GitHub](#packages-from-github).

## Linux

The presets use the system Qt 6.

```sh
sudo dnf install gcc-c++ cmake ninja-build qt6-qtbase-devel qt6-qtsvg-devel    # Fedora
sudo apt install g++ cmake ninja-build qt6-base-dev qt6-svg-dev             # Debian/Ubuntu, libqt6svg6-dev on 22.04

cmake --preset linux-debug
cmake --build --preset linux-debug
ctest --preset linux-debug
```

`build.sh` is the equivalent of `build.bat`: `./build.sh release run`.

`linux-debug-vcpkg` takes everything from vcpkg instead of the system, and needs `VCPKG_ROOT`.

## macOS

```sh
xcode-select --install
brew install cmake ninja qtbase qtsvg

cmake --preset macos-debug
cmake --build --preset macos-debug
ctest --preset macos-debug
```

`./build.sh release run` works here too. For a Qt from the official installer instead of Homebrew, add `-DCMAKE_PREFIX_PATH=$HOME/Qt/6.10.3/macos` to the first command. Use Qt 6.10 or newer with Xcode 26: Qt 6.8 does not link against the macOS 26 SDK, which dropped the AGL framework.

`packaging/deploy-macos.sh` builds `OpenTM.app` with Qt bundled and writes a `.dmg` to `dist/`. It builds for the machine it runs on; `--universal` covers Apple silicon and Intel, but needs a universal Qt, which the official one is and Homebrew's is not. The app is signed ad hoc, not notarized.

### Catch2

No mainstream distro packages Catch2 3 yet - Fedora, Debian and Ubuntu all still ship 2.x, which the tests do not compile against. So CMake looks for a system Catch2 3, and downloads v3.9.1 during configure when it does not find one. A system copy always wins when there is one.

## Packages from GitHub

Each pull request and each commit on `main` is built, tested and packaged for Linux, Windows and macOS. The packages are under "Artifacts" on the page of the run (Actions > Build, or Actions > Development build for `main`), for 30 days, and need a GitHub login to download. The name says what is inside: `0.0.3+1a2b3c4` is that commit on `main`, `0.0.3+pr2.1a2b3c4` is that commit of pull request 2 merged into its target. A tag `v*` makes a release, with packages that stay.

The newest packages of `main` are also in the [`dev` pre-release](../../../releases/tag/dev), without a login. Its files keep their names, and the page shows which commit each one is from.

`packaging/deploy-linux.sh` and `packaging/deploy-macos.sh` make the same packages locally; `--test` runs the unit tests first.

## Configure options

| | |
|---|---|
| `OPENTM_BUILD_TESTS` | `ON`. Turning it off also skips the Catch2 lookup, so a build needs no network. |
| `OPENTM_FETCH_CATCH2` | `ON`. Set `OFF` to require a system Catch2 3 and fail instead of downloading. |