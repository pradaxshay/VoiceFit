# VoiceFit (starter VST3, not yet compiled or tested)

## Build
Option A, no tools to install: put these files in a new GitHub repository (include the hidden .github folder),
open the Actions tab, run "Build VoiceFit", and download the file for your system.

Option B, on your computer: install CMake, Git and Visual Studio (C++) or Xcode, then run
    cmake -B build -DCMAKE_BUILD_TYPE=Release
    cmake --build build --config Release

## Install
Copy VoiceFit.vst3 to C:\Program Files\Common Files\VST3 (Windows) or /Library/Audio/Plug-Ins/VST3 (Mac).
In FL Studio: Options > Manage plugins > Find installed plugins.

## Use
1. Put VoiceFit first on your vocal's mixer track.
2. Load reference: an acapella works best.
3. Learn my voice, play 10-30 s of your dry vocal, Stop.
4. Set Amount.
