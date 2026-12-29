#!/bin/sh
# The film of QUILT and MORPH: video.sh FOLDER-WITH-MORPH OUT.mp4, from the root of the repository.
# FOLDER-WITH-MORPH: a checkout that has apps/morph and apps/common/wt.
# Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
set -e
M=$1; OUT=$2; T=$OUT.tmp; mkdir -p "$T"
gcc -O2 -Iapps/common/daw -Iapps/quilt -I"$M/apps/common/wt" -I"$M/apps/morph" -Iapps/musicgen -Isdk/include \
    apps/quilt/host/video.c apps/quilt/ql_ui.c "$M/apps/morph/morph_ui.c" apps/musicgen/mg_font.c apps/common/daw/dw_*.c "$M"/apps/common/wt/wt*.c -lm -o "$T/video.exe"
"$T/video.exe" "$T/raw.avi"
FONT=${FONT:-"C\\:/Windows/Fonts/segoeuib.ttf"}
F="fontfile='$FONT':fontsize=54:fontcolor=white:box=1:boxcolor=0x202040@0.88:boxborderw=26:x=(w-tw)/2:y=h*0.43"
ffmpeg -v error -y -i "$T/raw.avi" -i "$T/raw.avi.wav" -filter_complex "[0:v]drawtext=$F:text='Alt+2  →  MORPH':enable='between(t,9.05,9.62)',drawtext=$F:text='Alt+1  →  QUILT':enable='between(t,14.32,14.85)',fade=t=out:st=15.0:d=0.4[v];[1:a]volume=2dB,alimiter=limit=0.84:level=false,afade=t=in:d=0.05,afade=t=out:st=14.8:d=0.6[a]" \
    -map "[v]" -map "[a]" -c:v libx264 -crf 18 -preset slow -pix_fmt yuv420p -c:a aac -b:a 192k -movflags +faststart -t 15.4 "$OUT"
rm -r "$T"
