#!/bin/sh
# Emit the Windows resource script for one artwork source file.
# The screensaver list in Windows shows STRINGTABLE entry 1.
set -e
src="$1"
id=$(sed -n 's/^ *\.id = "\([^"]*\)".*/\1/p' "$src" | head -1)
title=$(sed -n 's/^ *\.title = "\([^"]*\)".*/\1/p' "$src" | head -1)
root=$(cd "$(dirname "$0")/.." && pwd)
icon="$root/build/icons/$(basename "$src" .c).ico"
cat <<RC
#pragma code_page(65001)
#include <winver.h>
STRINGTABLE
BEGIN
  1 "GALLERY $id \302\267 $title"
END
1 24 "$root/src/host/app.manifest"
RC
[ -f "$icon" ] && echo "1 ICON \"$icon\""
cat <<RC
VS_VERSION_INFO VERSIONINFO
FILEVERSION 1,0,0,0
PRODUCTVERSION 1,0,0,0
FILEOS VOS_NT_WINDOWS32
FILETYPE VFT_APP
BEGIN
  BLOCK "StringFileInfo"
  BEGIN
    BLOCK "040904B0"
    BEGIN
      VALUE "CompanyName", "EUIYUN"
      VALUE "FileDescription", "GALLERY $id \302\267 $title"
      VALUE "ProductName", "GALLERY Screensavers"
      VALUE "LegalCopyright", "\302\251 EUIYUN. All rights reserved."
      VALUE "FileVersion", "1.0.0"
      VALUE "ProductVersion", "1.0.0"
    END
  END
  BLOCK "VarFileInfo"
  BEGIN
    VALUE "Translation", 0x409, 1200
  END
END
RC
