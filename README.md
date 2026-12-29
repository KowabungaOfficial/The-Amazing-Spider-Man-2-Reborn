# The Amazing Spider-Man 2 Reborn

The Amazing Spider-Man 2 (2014) on modern PCs: Vulkan through DXVK, 4K and ultrawide, 120 fps and beyond at the right game speed, a FOV slider up to 120, render scale, sharper and further shadows, a new TAA, Temporal SMAA and SMAA, copies of the autosave you can load, camera options, lots of post-processing, new CONTROLLER, VIDEO and GRAPHICS tabs inside the game's own Settings menu, support for almost every controller with button prompts to match and buttons you can rearrange, and smooth cutscenes.

> [!WARNING]
> Claude was used to do a lot of this work.
>
> I just provide files and give it the vision.

The mod is `d3d9.dll`, which sits next to the game, plus the `ASM2Reborn` folder (DXVK for Vulkan, the controller layouts, the button pictures and the readme). None of the game's files is changed, except for the names of the three start-up movies while they are skipped.


Installation
-------

1. Download the zip from the latest release on the [Releases](../../releases).
2. Copy `d3d9.dll` and the `ASM2Reborn` folder to the game directory next to `Game.exe`.
3. Start `Game.exe` (starting `ASM2Launcher.exe` or the game from Steam also works: the old launcher is skipped).

To uninstall: in the mod's menu (F1, or Back + Start), Fixes tab, turn off "Skip start-up movies", quit, then delete `d3d9.dll` and the `ASM2Reborn` folder.


Features
-------

- **Vulkan (DXVK):** on by default, with a switch back to DirectX 9.
- **Resolution and view:** 4K, ultrawide and every other mode your screen offers, with the right aspect ratio. Fullscreen at any refresh rate, borderless window or windowed.
- **Frame rate:** 30 to 500 fps, or your refresh rate. The engine is given the real frame time, and its physics and its game logic step once per frame instead of in fixed 1/60 s steps.
- **Field of view:** 50 to 120 degrees, applied at once. Cutscene FOV lock (on by default) keeps the game's own framing in cutscenes.
- **Camera:** auto-centering (the camera turning back behind him as he moves) Off, Slow (half the game's speed, the default) or Normal; and Zoom when idle: off keeps the camera at its moving distance.
- **Render scale:** 50 to 200%.
- **Smooth cutscenes and lip sync:** cutscenes move by the frame time, steered to stay in step with their soundtrack, with a Lip sync setting.
- **Anti-aliasing:** TAA (the default), Temporal SMAA, SMAA (Low to Ultra), FXAA Ultra or FXAA, drawn before the HUD so text and icons stay sharp. TAA follows the camera and every moving character, car and object, looks after wires, fences and railings, and uses SMAA Ultra where a spot was just uncovered. TAA has a sharpness setting, and all of them work together with any render scale.
- **Shadows:** shadow resolution up to 8192, a shadow distance setting, and smoother edges for the shadows of the sun, lamps and point lights, at the game's own softness.
- **Overall look:** one switch between the game's ORIGINAL look and the mod's IMPROVED one.
- **LOAD GAME and copies of the autosave:** the main menu reads CONTINUE, LOAD GAME, NEW GAME, SETTINGS, CREDITS, QUIT GAME. The mod keeps the current autosave and the two before it in `ASM2Reborn/saves`; LOAD GAME lists them with their dates and plays from the one you choose.
- **QUIT GAME in the pause menu:** below QUIT, with the game's own "Do you want to quit?" box.
- **Graphics options in the game's own menu:** every launcher option and the presets, and beyond: draw distance up to Maximum, very high particles, 16x texture filtering, sharper level of detail, and separate switches for motion blur, depth of field, bloom, vignette, chromatic aberration, film grain, lens flare, god rays, light shafts, ambient occlusion, camera shake, heat haze, halo glow, color grading, TAA sharpness, fog and the Web Rush overlay. God rays off and depth of field off also leave out the passes that draw them.
- **Post-processing:** looks (Clean, Vivid, Cinematic, Comic Book, Noir, Golden Hour, Night City), exposure, colour, tone curves, vignette, film grain and more, with a before/after split view.
- **Controllers:** Xbox, DualShock 4, DualSense, Switch Pro and most other pads, with camera speed per axis, response curve, deadzones, invert, vibration strength and an A/B swap.
- **Button prompts that match the pad:** PlayStation and Nintendo pictures with those pads, in menus, loading screens and play.
- **Rearrange the buttons:** the CONTROLLER tab gives any of A, B, X, Y, LB, RB, LT, RT and Back another job. The jobs swap, so every job keeps a button, and the prompts follow.
- **Updates:** a few seconds after the start the mod looks on this page's Releases for a newer version. If there is one, the main menu asks once: YES downloads it, installs it and starts the game again, with your settings and saves kept; NO asks again at the next start; NEVER SHOW AGAIN turns the question off (Settings, VIDEO, UPDATE NOTIFICATIONS turns it back on). Nothing is downloaded or installed unless you choose YES.
- **Fixes:** the game no longer drops to 800x600 when it thinks the graphics card has too little memory for the chosen settings, start-up movies skipped (option), video memory reported correctly for modern cards, a short clean display mode list, no "safe mode" after an unclean exit, the launcher no longer needed.


Where the options are
-------

Settings (main menu or pause menu), or F1 / Back + Start for the mod's own menu.

| Tab | Options |
| --- | --- |
| CONTROLLER | The button for each job |
| VIDEO | Resolution, aspect ratio, render scale, display mode, VSync, frame rate, field of view, cutscene FOV lock, camera options, lip sync, anti-aliasing, TAA sharpness, TAA + SMAA, motion blur, depth of field, bloom, vignette, chromatic aberration, update notifications |
| GRAPHICS | Overall look, quality preset, texture filtering, shadow quality, shadow resolution, shadow distance, smooth shadows, ambient occlusion, light shafts, god rays, particles, draw distance, level of detail, city life density, heat haze, halo glow, lens flare, fog, color grading, film grain, camera shake, Web Rush overlay, HUD at screen edges |
| F1 menu | All of the above, plus post-processing, controller settings and fixes |

The tabs are in the game's own languages (English, French, German, Italian, Spanish, Portuguese and Russian), and work with a controller, the keyboard and the mouse.


Building
-------

See [source/BUILDING.txt](source/BUILDING.txt). In short, with MinGW-w64 (`i686-w64-mingw32-g++`):

```
cd source
./get-deps.sh
./build.sh
```


Credits
-------

- [DXVK](https://github.com/doitsujin/dxvk) (zlib licence), [Dear ImGui](https://github.com/ocornut/imgui) (MIT), [SDL 3](https://www.libsdl.org/) (zlib licence), [MinHook](https://github.com/TsudaKageyu/minhook) (BSD 2-clause), [SMAA](https://github.com/iryoku/smaa) (MIT) and the sharpening of [FidelityFX CAS](https://github.com/GPUOpen-Effects/FidelityFX-CAS) (MIT), and the controller layouts of [SDL_GameControllerDB](https://github.com/mdqinc/SDL_GameControllerDB) (zlib licence). Their licences are in `ASM2Reborn/licenses`.

The Amazing Spider-Man 2 Reborn is released under the MIT licence. The Amazing Spider-Man 2 is © Activision and Marvel.
