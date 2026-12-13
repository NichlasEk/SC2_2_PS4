# EutherPort 1.0 distribution inventory

The Linux archive contains source, build recipes, file names and checksums,
documentation, and the installer artwork and music. The icon and backdrop
come from [render.sh](eutherport/assets/render.sh) using librsvg and
ImageMagick. [compose_sc2.py](eutherport/assets/compose_sc2.py) synthesizes
the samples and writes all three tracker modules. No gameplay captures
are part of this archive.

The Windows 1.1 preview ZIP wraps the source archive with launchers.
[Windows setup](eutherport/windows/toolchain.sh) downloads OpenOrbis 0.5.4,
[glslang](https://github.com/KhronosGroup/glslang) 16.6.0 and Debian's
libssl1.1 package for local use. These downloads are separate from the ZIP.

## Included third-party code and notices

- SC2-Android-Recomp contributors, [MIT notice](runtime/d3d9/LICENSE-MIT-sc2-android-recomp.txt).
- Sean Barrett, stb_vorbis, [MIT or public domain dedication in source](runtime/d3d9/sc2_audio_stb_vorbis.c).
- OpenGNM patch inputs and context retain their upstream notices for
  [opengnm](eutherport/deps/opengnm-LICENSE.txt),
  [opengnm-psbc](eutherport/deps/opengnm-psbc-LICENSE.txt) and
  [vulkan-ps4](eutherport/deps/vulkan-ps4-LICENSE.txt).

## Local build inputs

- [setup-deps.sh](eutherport/setup-deps.sh) pins OrbisRecompProvisioner,
  OpenGNM, Vulkan-Headers and SPIRV-Headers. Consult each checkout for its
  terms. The installer links OrbisRecompProvisioner locally.
- [build-disc-tools.sh](eutherport/build-disc-tools.sh) downloads
  [StormLib](https://github.com/ladislav-zezula/StormLib/blob/d60b7e6d3501474f4d92c7b9c752a37e78385f67/LICENSE)
  with its bundled compression and cryptography sources. The optional
  browser reader uses Emscripten. Neither compiled reader ships here.
- The user provides [OpenOrbis](https://github.com/OpenOrbis/OpenOrbis-PS4-Toolchain).
  Local packaging reads libc.prx, libSceFios2.prx and right.sprx from its
  hello_world sample when present. This release excludes SDK modules and
  all PS4 packages. No permission to redistribute SDK files is implied.
- [EutherSphere](https://github.com/NichlasEk/EutherSphere) is a separate
  dependency for network play.

Use your own supported game disc. Keep the ISO, local packages, game code,
compiled game shaders, maps and extracted media private. StarCraft II and
Wings of Liberty identify the supported Blizzard Entertainment game.
This independent project is unaffiliated with Blizzard Entertainment or Sony.
