# NEBULA changelog

## v0.6.0

- Added a commercial binary license for original NEBULA code, subject to all third-party terms and platform rules.
- Save and close partial macro recordings on attempt reset, level exit, and mod unload.
- Restore hitbox-debug and attempt-label overrides when the mod unloads; close the custom menu on unload/level exit. Keep Safe Mode test marking through attempt persistence.
- Updated project metadata and build target for Geometry Dash 2.2091 / Geode 6.1.0.
- Expanded the multi-page menu and settings for Gameplay, Visuals and Tools.
- Added/retained Noclip, scheduler-based Speedhack, Instant Complete and Safe Mode.
- Added adjustable Speed multiplier, speed-linked audio pitch, Jump Hack and Auto Practice.
- Added FPS animation-interval target, experimental 240–1000 TPS substep bypass, and physics Frame Stepper.
- Added Auto Clicker CPS/hold duration and optional Player 2 support.
- Hardened automatic input release when clicker is disabled, a level is reset, a macro ends, or the level is exited.
- Auto Clicker timing follows the selected TPS target when TPS Bypass is enabled.
- Added StartPos switching, hitbox debug draw and hitboxes-on-death.
- Added input macro recording/replay with held-button cleanup on completion, death or stop.
- Added Clean Slayer, Practice and Max Trainer presets and custom profile save/load.
- Added No Particles (conditionally compiled if the Geode SDK exposes the particle modify header), SFX/death sound muting, death visual suppression, no camera shake, no mirror, no glow, no scene fade, hide attempts and accurate percent.
- Restores audio pause/pitch overrides when leaving a level or unloading the mod.
- Preserves player and wave trails.
- Updated GitHub Actions workflow for Windows artifact builds.
- Safe Mode remains enabled by default to mark cheat-assisted attempts as test mode.

## Known limitations
- No predictive Click Between Frames / input-buffer system or autonomous level-solving bot.
- Macro playback is input replay, not an autonomous level-solving bot; timing can desync.
- Noclip suppresses ordinary death handling, not every custom collision or level mechanic.
- FPS setting changes Cocos animation interval; it does not guarantee a target FPS.
- Build and in-game runtime validation are still required before release.
