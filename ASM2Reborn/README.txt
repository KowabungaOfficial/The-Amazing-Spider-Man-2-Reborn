The Amazing Spider-Man 2 Reborn 1.12
====================================

Modern PC fixes and options for The Amazing Spider-Man 2 (2014, Beenox).

All settings are in the game: press F1, or Back + Start on a controller
(Share + Options on PlayStation). The menu works with a controller, the
keyboard or the mouse. The video and graphics settings are also in the
game's own Settings menu, in new tabs (CONTROLLER, VIDEO and GRAPHICS), in
the game's own languages.


INSTALL
-------
1. Copy d3d9.dll and the ASM2Reborn folder next to Game.exe.
2. Start Game.exe. Starting ASM2Launcher.exe or the game from Steam also
   works: the old launcher is skipped (hold Shift while starting to see it).

None of the game's packages is changed. While the start-up movies are
skipped, the three files in Video\LogosIntros have ".asmr-off" added to
their names. The game's display settings are written where the launcher
keeps them (the registry).

UNINSTALL
  1. In the mod's menu, Fixes tab, turn off "Skip start-up movies" and start
     the game once: the three movies get their names back.
  2. Delete d3d9.dll and the ASM2Reborn folder.


WHAT IT DOES
------------
Renderer
  - Vulkan through DXVK by default, with a switch back to DirectX 9
  - Falls back to DirectX 9 on its own when no Vulkan driver is found

Display
  - Any resolution, including 4K and ultrawide, in the right shape: the game
    only knows 16:9 and leaves the rest of a wider screen black
  - Aspect ratio setting (VIDEO tab and F1): AUTO, 5:4, 4:3, 16:10, 16:9,
    21:9 or 32:9
  - Ultrawide: the world fills the screen, the HUD's side pieces (small map,
    objectives, health, combo, tips) sit at the screen's edges (HUD AT
    SCREEN EDGES, GRAPHICS tab; off keeps them in the middle 16:9), fades
    cover the whole screen, and menus, loading screens and texts keep their
    shape in the middle
  - Fullscreen at any refresh rate, borderless window, or windowed
  - Render scale, 50 to 200%
  - The launcher is no longer needed

Frame rate and camera
  - 60 FPS cap removed: 30 to 500 FPS, or your refresh rate. The game is given
    the real frame time, so its speed stays right
  - Precise frame pacing and a steady frame time
  - Game logic at the frame rate: the game moves Spider-Man, the web swing,
    enemies and physics in fixed 1/60 s ticks, so above 60 FPS they moved on
    some frames only. The logic now ticks once per frame, at the frame's own
    length (still 60 times a second below 60 FPS)
  - Fixed: above 60 FPS, mission 2 ("On the Trail of a Killer") stopped for
    good after its opening flight. The game moves Spider-Man out of the
    flight by a share of the distance on every frame, whatever the frame's
    length, so at 120 FPS he went twice as far, came down on a roof, and the
    web-swing lesson waiting in the street never started. Each step now
    follows the frame's length
  - Field of view from 50 to 120 degrees (horizontal), applied at once.
    Menus and the HUD keep their size
  - Cutscene FOV lock (on by default): story cutscenes keep the game's own
    framing
  - Smooth cutscenes (on by default): cutscenes move by the frame time and
    are steered to stay on their soundtrack, with a Lip sync setting
  - Camera auto-centering on foot: Off, Slow (half the game's speed, the
    default) or Normal; and Zoom when idle: off keeps the camera at its
    moving distance. (This game's fight camera never centers by itself.)

The game's own Settings menu
  - Three new tabs below CONTROLS, in the game's own style:
      CONTROLLER  the button for each of the game's jobs
      VIDEO       resolution, aspect ratio, render scale, display mode,
                  VSync, frame rate, field of view, cutscene FOV lock,
                  camera options, lip sync, anti-aliasing, TAA sharpness,
                  TAA + SMAA, motion blur, depth of field, bloom, vignette,
                  chromatic aberration, update notifications
      GRAPHICS    overall look, quality preset, texture filtering, shadow
                  quality, resolution, distance and smoothness, ambient
                  occlusion, light shafts, god rays, particles, draw
                  distance, level of detail, city life density, heat haze,
                  halo glow, lens flare, fog, color grading, film grain,
                  camera shake, Web Rush overlay, HUD at screen edges
    They work like the game's own tabs with a controller, the keyboard and
    the mouse, in the main menu and the pause menu. Settings that need a
    restart say so at the bottom of the screen.

Saves and menus
  - LOAD GAME in the main menu: the current autosave and the two before it,
    with the date and time of each (copies kept in ASM2Reborn\saves)
  - QUIT GAME in the main menu and in the pause menu

Graphics
  - Every launcher option and the presets, now in the game, and beyond them:
    draw distance Very High, Ultra and Maximum, very high particles, 16x
    texture filtering, sharper level of detail
  - OVERALL LOOK: ORIGINAL draws the game as it comes, IMPROVED is the mod's
    own choice, and CUSTOM shows when you have changed something since
  - Bloom, depth of field, heat haze, god rays and the other effects switch
    at once
  - God rays off and depth of field off also leave out the passes that draw
    them, so they cost nothing
  - Switches of their own for motion blur, depth of field, bloom, vignette,
    chromatic aberration, film grain, lens flare, god rays, light shafts,
    ambient occlusion, camera shake, heat haze, halo glow, color grading,
    TAA sharpness, fog, anti-aliasing and the Web Rush overlay

Shadows
  - Shadow resolution up to 8192 (AUTO follows the shadow quality). In 1.01
    this setting had no effect
  - SHADOW DISTANCE: the sun's detailed shadows reach further, and the
    furthest ones too (NORMAL is the game's own, FAR is the default,
    MAXIMUM reaches furthest)
  - SMOOTH SHADOWS: softer steps and less crawling on shadow edges, for the
    sun, lamps and point lights, at the game's own softness

Anti-aliasing (after the game's own effects and before the HUD, so text and
icons stay sharp; changing it applies at once)
  - TAA (the default), Temporal SMAA, SMAA (low to ultra), FXAA Ultra, FXAA,
    or none
  - TAA adds up many slightly shifted frames for each spot of the picture. It
    follows the camera and every moving character, car and object, keeps thin
    things (wires, fences, railings) from flickering, and drops what no
    longer fits, so little trails behind. Where a spot was just uncovered it
    uses SMAA Ultra (TAA + SMAA, on by default)
  - TAA SHARPNESS sets how much TAA sharpens its picture (0 to 100%)
  - All of them work together with a render scale above 100%
  - In 1.01, TAA and Temporal SMAA ran without their earlier frames and over
    the HUD, so they did little and softened the text. That is fixed

Post-processing (instant, with a before/after split view)
  - Looks: Clean, Vivid, Cinematic, Comic Book, Noir, Golden Hour, Night City
  - Exposure, brightness, contrast, saturation, vibrance, gamma, temperature,
    tint, shadows, midtones, highlights, tone curves, soft bloom, vignette,
    chromatic aberration, film grain, dithering

Controller
  - Xbox controllers as before, plus DualShock 4, DualSense, Switch Pro and
    most other pads. Layouts for other pads come from
    ASM2Reborn\gamecontrollerdb.txt (SDL_GameControllerDB)
  - Button prompts in the pad's own style, PlayStation and Nintendo
    pictures included, in menus, on loading screens and in play
  - Any of A, B, X, Y, LB, RB, LT, RT and Back can do another one's job
    (Settings, CONTROLLER tab). The jobs swap, so every job keeps a button,
    and the prompts follow
  - Camera speed per axis, response curve, deadzones, invert X/Y, vibration
    strength, A/B swap

Updates
  - A few seconds after the start, the mod looks on GitHub for a newer version.
    If there is one, the main menu asks once in that session, with the version
    you have and the new one:
      YES               downloads it, installs it and starts the game again.
                        Your settings and saves are kept
      NO                asks again at the next start
      NEVER SHOW AGAIN  turns the question off. UPDATE NOTIFICATIONS, at the
                        end of the VIDEO tab, turns it back on from the next
                        start on (also in F1, About tab)
  - Nothing is downloaded or installed unless you choose YES
  - The download is checked before anything is replaced, and if a file cannot
    be written, the old ones are put back
  - To look for a new version the mod asks api.github.com for the latest
    release; it sends only its own name with that. With UPDATE NOTIFICATIONS
    off it does not go online on its own

Other fixes
  - The game no longer drops to 800x600 when it thinks the graphics card has
    too little memory for the chosen settings. It compared a rough guess of its
    own with a number from an old Windows function, and now leaves the choice
    to you
  - Screen modes below 60 Hz (59 Hz, for instance) are no longer left out
  - The mouse pointer no longer creeps to the top of the screen in a window
  - Start-up movies skipped (option)
  - Video memory reported right on modern cards
  - Short, clean display mode list
  - No "safe mode" after an unclean exit
  - Option to keep the game on the first 4 to 16 CPU threads


FILES
-----
d3d9.dll                        the mod
ASM2Reborn\ASM2Reborn.ini       your settings (made on the first start)
ASM2Reborn\ASM2Reborn.log       log of the last start, useful for bug reports
ASM2Reborn\dxvk\d3d9.dll        DXVK 3.2.1
ASM2Reborn\dxvk.conf            written on every start from your settings
ASM2Reborn\gamecontrollerdb.txt controller layouts
ASM2Reborn\data\ButtonIcons.asmricons
                                the button pictures for the prompts
ASM2Reborn\saves                copies of the autosave
ASM2Reborn\cache                the mod's shaders, ready made
ASM2Reborn\licenses             licences of what the mod uses


NOTES
-----
- Changing the resolution, display mode, renderer or some graphics quality
  settings needs a restart. The mod's menu has a "Restart now" button.
- The addresses the mod uses are for the PC version's Game.exe and
  Data\Gamelogic.dll of July 2015. With another version the mod says so in
  the log and leaves those parts of the game as they are.
- The game has no screen-space reflections, no lens dirt and no automatic
  exposure, so there is nothing to switch for those. Vignette and chromatic
  aberration come from the mod.
- The IMPROVED look needs a faster graphics card than the ORIGINAL one. If the
  game runs too slowly, lower the render scale, DRAW DISTANCE, SHADOW DISTANCE
  and SHADOW RESOLUTION first.
- Button prompts and the CONTROLLER tab were tested with test pads made in
  software, not with real PlayStation or Nintendo pads.


CREDITS
-------
DXVK by Philip Rebohle and Joshua Ashton (zlib licence), Dear ImGui by Omar
Cornut (MIT), SDL 3 (zlib licence), MinHook by Tsuda Kageyu (BSD 2-clause),
SMAA by Jorge Jimenez and others (MIT), sharpening after AMD FidelityFX CAS
(MIT), controller layouts from SDL_GameControllerDB (zlib licence).
The licences are in ASM2Reborn\licenses.
