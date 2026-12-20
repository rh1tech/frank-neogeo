# frank-neogeo

the SNK Neo Geo (AES / MVS) emulator

Boards: M2. Built on [MURR](https://github.com/rh1tech/murr).

## Build

```
git clone --recursive https://github.com/rh1tech/frank-neogeo
./build.sh M2          # build-<board>/<board>_frank-neogeo.uf2
./flash.sh M2          # or copy the .uf2 to the board in BOOTSEL mode
```

## SD card

```
/neogeo/*.neo          the games (TerraOnion NeoBuilder .neo files)
/neogeo/bios/          the BIOS: neogeo.zip (MAME's, with UniBIOS)
/neogeo/settings.ini   the settings, written by the menus
/neogeo/saves/         save states: four a game, each with its picture
/neogeo/metadata.bin   box art (optional)
```

`metadata.bin` comes from libretro's Neo Geo thumbnails. The browser finds a
game's cover by the title in its .neo header:

```
git clone --depth 1 https://github.com/libretro-thumbnails/SNK_-_Neo_Geo
tools/mkmeta.py SNK_-_Neo_Geo/Named_Boxarts metadata.bin            # every cover
tools/mkmeta.py SNK_-_Neo_Geo/Named_Boxarts metadata.bin /path/neo  # only these games'
```

## Licence

GPL-3.0-or-later. Copyright (c) 2026 Mikhail Matveev <xtreme@rh1.tech>.
