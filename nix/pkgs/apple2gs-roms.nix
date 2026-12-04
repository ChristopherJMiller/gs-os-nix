# Apple's Apple IIgs ROM, as MAME 0.289's `apple2gs` set wants it: a directory
# holding apple2gs.zip, for MAME's -rompath (docs/RUNNING.md, Route 3).
#
# The ROM is copyrighted and not redistributable. This repository neither
# ships it nor says where to find one (DECISIONS.md D13): the hash is pinned
# here, and the owner of a copy adds it to the store by hand, once. Nothing
# that needs it is in `nix flake check`.
{ requireFile
, runCommand
}:

let
  zip = requireFile {
    name = "apple2gs.zip";
    hash = "sha256-lvd8n89yhUQt+83apP0ReYIBNr3mXo3uy01B2j2qVX8=";
    message = ''
      The Apple IIgs ROM set for MAME 0.289 is not in the Nix store.

      It is a file named apple2gs.zip holding four ROMs (name, CRC32):
        341-0728        8d410067
        341-0748        18190283
        341s0632-2.bin  e1c11fb0
        344s0047.bin    2d541944
      Its SHA-256 must be sha256-lvd8n89yhUQt+83apP0ReYIBNr3mXo3uy01B2j2qVX8=.
      It is copyrighted; this repository does not ship it or say where to get it.

      With your copy at hand, add it to the store once:
        nix-store --add-fixed sha256 apple2gs.zip
      Keep the file: a Nix garbage collection can drop the store copy, and the
      same command adds it back. (docs/RUNNING.md, Route 3.)
    '';
  };
in
runCommand "apple2gs-roms" { } ''
  mkdir -p $out
  ln -s ${zip} $out/apple2gs.zip
''
