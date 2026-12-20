# frank-neogeo

the SNK Neo Geo (AES / MVS) emulator

Boards: M2. Built on [MURR](https://github.com/rh1tech/murr).

## Build

```
git clone --recursive https://github.com/rh1tech/frank-neogeo
./build.sh M2          # build-<board>/<board>_frank-neogeo.uf2
./flash.sh M2          # or copy the .uf2 to the board in BOOTSEL mode
```

## Licence

GPL-3.0-or-later. Copyright (c) 2026 Mikhail Matveev <xtreme@rh1.tech>.
