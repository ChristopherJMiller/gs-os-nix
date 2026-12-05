# mkA2gsVolume { name; volume; files; }
#
# A fresh 800 KB ProDOS volume for the emulated IIgs's second drive (flop4;
# docs/RUNNING.md, Route 3), made with cadius. `files` maps a path on the
# volume -- its last part with cadius's `#TTAAAA` file type and aux type --
# to a file: { "CVM#B3DB03" = ...; "Data/HELLO.TXT#040000" = ...; }. The
# folders the paths need are made first. Every file is read back and
# compared, as mkA2gsDisk's are: cadius 1.4.5 can write a large file short,
# list it whole, and say nothing (docs/EMULATOR.md, "For plan 2").
#
# $out/volume.po is the volume; $out/catalog.txt what cadius lists on it.
{ lib
, runCommand
, cadius
}:

{ name
, volume
, files
}:

let
  parts = p: lib.splitString "/" p;
  folderOf = p: lib.concatStringsSep "/" (lib.init (parts p));
  # every folder a path needs, outermost first: "a/b/F" -> [ "a" "a/b" ]
  ancestors = p:
    let ps = lib.init (parts p);
    in lib.genList (i: lib.concatStringsSep "/" (lib.take (i + 1) ps)) (lib.length ps);
  folders = lib.sort (a: b: lib.length (parts a) < lib.length (parts b))
    (lib.unique (lib.concatMap ancestors (lib.attrNames files)));
  onVolume = p: "/${volume}" + lib.optionalString (folderOf p != "") "/${folderOf p}";
  plain = p: lib.head (lib.splitString "#" p);
  leaf = p: lib.last (parts p);
in
runCommand "a2gs-volume-${name}" { nativeBuildInputs = [ cadius ]; } ''
  cadius CREATEVOLUME vol.po ${volume} 800KB --quiet
  ${lib.concatMapStrings (d: ''
    cadius CREATEFOLDER vol.po '/${volume}/${d}' --quiet
  '') folders}
  mkdir stage back
  ${lib.concatStrings (lib.mapAttrsToList (p: src: ''
    cp ${src} 'stage/${leaf p}'
    cadius ADDFILE vol.po '${onVolume p}' 'stage/${leaf p}' --quiet
    rm 'stage/${leaf p}'
  '') files)}
  cadius CHECKVOLUME vol.po > check.txt
  cadius CATALOG vol.po > catalog.txt
  ${lib.concatStrings (lib.mapAttrsToList (p: src: ''
    cadius EXTRACTFILE vol.po '/${volume}/${plain p}' back/ --quiet
    cmp ${src} 'back/${leaf p}' || { cat catalog.txt; echo "${p} does not read back as written"; exit 1; }
    rm 'back/${leaf p}'
  '') files)}
  mkdir -p $out
  cp vol.po $out/volume.po
  cp catalog.txt $out/
''
