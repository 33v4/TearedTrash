# TearedTrash (by TearedTech)

3-band distortion (Warm, Clip, Fold, Crush) into chorus, delay and reverb. VST3 for Windows.

## Build it (nothing to install)
1. On github.com, make a new **private** repository.
2. Unzip this. Click **uploading an existing file** and drag in everything inside the TearedTrash folder, including `.github`.
3. Open the **Actions** tab and wait for "Build VST3" to turn green (roughly 5-15 minutes).
4. Open that run and download **TearedTrash-Windows-VST3** under Artifacts. Unzip it.
5. Copy the whole `TearedTrash.vst3` folder to `C:\Program Files\Common Files\VST3`.
6. In FL Studio: Options > Manage plugins > Find installed plugins. Load it on a mixer effect slot.

No run in Actions? `.github` didn't upload. Use Add file > Create new file, name it
`.github/workflows/build.yml`, and paste in that file's contents.

## Notes
- The shield sound plays each time you open the window (never during export). Click the image to skip it.
- Double-click a knob to reset it.
- The potion image and sound belong to Epic Games, so keep this for personal use and don't share or sell it.
