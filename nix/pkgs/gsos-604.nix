# Apple IIgs System 6.0.4's boot disk (2016, free to download): the 800 KB
# ProDOS-order System.Disk.po, as the release publishes it. Fetched by hash,
# never vendored (docs/SOURCES.md). Its MD5 is the release's own MD5.txt's:
# a2af21d0640abfc5f5919dce4299a104.
{ fetchurl
, runCommand
}:

let
  disk = fetchurl {
    name = "System.Disk.po";
    url = "https://mirrors.apple2.org.za/ftp.apple.asimov.net/images/gs/os/gsos/"
      + "Apple_IIGS_System_6.0.4/PO%20Disk%20Images/System.Disk.po";
    hash = "sha256-SW+NgNUk3tQjmOeyT2JpShVi1Lvl2TPqy/OR86JrWZo=";
  };
in
runCommand "gsos-604" { } ''
  mkdir -p $out
  cp ${disk} $out/System.Disk.po
''
