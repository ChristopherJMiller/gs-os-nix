# mkA2gsDisk { name; start ? null; data ? { }; cardSlot ? 4; }
#
# A boot disk for the emulated IIgs (docs/RUNNING.md, Route 3): GS/OS 6.0.4's
# System.Disk.po, edited with cadius. With `start` (a GS/OS load file),
# /System.Disk/System/Start -- the Finder -- is replaced by it, so GS/OS runs
# it after boot (type $B3 S16, aux $DB03, as the Finder's). /System.Disk/Data/
# holds CARD.SLOT, the card's slot as one ASCII digit, which a program on the
# disk reads to find the card without probing other slots' soft switches,
# and each `data` entry (name = path).
#
# $out/boot.po is the disk; $out/boot.json says its card slot, which `a2gs
# start` holds the machine to.
{ lib
, runCommand
, cadius
, gsos-604
}:

{ name
, start ? null
, data ? { }
, cardSlot ? 4
}:

runCommand "a2gs-disk-${name}" { nativeBuildInputs = [ cadius ]; } ''
  cp ${gsos-604}/System.Disk.po boot.po
  chmod +w boot.po
  ${lib.optionalString (start != null) ''
    cadius DELETEFILE boot.po /System.Disk/System/Start --quiet
    cp ${start} 'Start#B3DB03'
    cadius ADDFILE boot.po /System.Disk/System 'Start#B3DB03' --quiet
  ''}
  cadius CREATEFOLDER boot.po /System.Disk/Data --quiet
  printf '%d' ${toString cardSlot} > 'CARD.SLOT#040000'
  cadius ADDFILE boot.po /System.Disk/Data 'CARD.SLOT#040000' --quiet
  ${lib.concatStrings (lib.mapAttrsToList (n: p: ''
    cp ${p} '${n}'
    cadius ADDFILE boot.po /System.Disk/Data '${n}' --quiet
  '') data)}
  cadius CHECKVOLUME boot.po > check.txt
  cadius CATALOG boot.po > catalog.txt
  # Every file added reads back exact: cadius 1.4.5 can write a large file
  # short onto a disk with the room for it, list it whole, and say nothing
  # (docs/EMULATOR.md, "For plan 2").
  mkdir back
  ${lib.optionalString (start != null) ''
    cadius EXTRACTFILE boot.po /System.Disk/System/Start back/ --quiet
    cmp ${start} 'back/Start#B3DB03' || { echo "Start does not read back as written"; exit 1; }
  ''}
  ${lib.concatStrings (lib.mapAttrsToList (n: p: ''
    cadius EXTRACTFILE boot.po '/System.Disk/Data/${lib.head (lib.splitString "#" n)}' back/ --quiet
    cmp ${p} 'back/${n}' || { echo "${n} does not read back as written"; exit 1; }
  '') data)}
  ${lib.optionalString (start != null) ''
    # the Finder has a resource fork (S16+); a load file from orcalink does not
    grep -qE '^ +Start +S16 ' catalog.txt || { cat catalog.txt; echo "Start was not replaced"; exit 1; }
  ''}
  grep -q 'CARD.SLOT' catalog.txt || { cat catalog.txt; echo "CARD.SLOT missing"; exit 1; }
  mkdir -p $out
  cp boot.po catalog.txt $out/
  echo '{"card_slot": ${toString cardSlot}}' > $out/boot.json
''
