# a2gs: the harness that drives the emulated IIgs (docs/RUNNING.md, Route 3).
# `nix run .#a2gs -- start`. MAME with the card, the ROM directory, the
# harness's Lua and a default boot disk come in through the environment; any
# of them already set by the caller is kept, so a recipe can point at its
# own disk with A2GS_DISK.
{ lib
, writeShellApplication
, python313
, mame-a2nix
, apple2gs-roms
, disk
, src
}:

let
  python = python313.withPackages (ps: [ ps.pillow ]);
in
writeShellApplication {
  name = "a2gs";
  runtimeInputs = [ python ];
  text = ''
    export PYTHONPATH="${src}''${PYTHONPATH:+:$PYTHONPATH}"
    export A2GS_MAME="''${A2GS_MAME:-${mame-a2nix}/bin/mame}"
    export A2GS_ROMPATH="''${A2GS_ROMPATH:-${apple2gs-roms}}"
    export A2GS_LUA="''${A2GS_LUA:-${src}/harness.lua}"
    export A2GS_DISK="''${A2GS_DISK:-${disk}/boot.po}"
    exec python3 -m a2gs "$@"
  '';
}
