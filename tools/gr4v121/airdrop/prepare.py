#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Prepare a private AIRDROP folder from the user's 2.24.0 package and rebuilt Owly."""
import hashlib
from pathlib import Path
import re
import shutil
import sys

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[2]
BUNDLE = ROOT / "ui/airdrop-bundle.ts"


def radio(script):
    def edit(old, new, count=1):
        nonlocal script
        if script.count(old) != count:
            raise ValueError(old)
        script = script.replace(old, new)

    # Start the background workers with a generation number. A retiring
    # browse loop must not wake up during the next send or retune.
    edit('CH=44', 'CH=$(cat "$D/channel" 2>/dev/null)')
    edit('while [ -f $D/search.on ]; do', 'while [ "$(cat $D/search.on 2>/dev/null)" = "$GEN" ]; do', 2)
    edit('  : > $D/search.on', '''  GEN=$$
  echo "$GEN" > $D/search.on''')
    edit('  [ "$(phase)" = ready ] || [ "$(phase)" = down ] || { echo busy; return; }',
         '''  case "$2" in 149|44) CH=$2 ;; *) echo bad; return ;; esac
  case "$(phase)" in
    ready) RESTART=0; : > $D/up.out ;;
    search) RESTART=1 ;;
    *) echo busy; return ;;
  esac''')
    edit('up) cmd_up "$2" ;;', 'up) cmd_up "$2" "$3" ;;')
    edit('    # the chip is back, with the new firmware', '''    if [ "$RESTART" = 1 ]; then
      search_off
      for p in $(pidof GRLRADIO); do kill "$p" 2>/dev/null; done
      sleep 1
      ifconfig rtap down 2>/dev/null
      ./AIRPROBE priv mlan0 netmon 0
    fi
    : > ls; : > peers
    echo "$CH" > channel
    echo "CH=$CH"
    # the chip is back, with the new firmware''')
    edit('    B=$(pidof bled)', '''    if [ "$RESTART" = 0 ]; then
    B=$(pidof bled)''')
    edit('    : > radio.out', '    fi\n    : > radio.out')
    edit('  ) > $D/up.out', '  ) >> $D/up.out')
    # An earlier build may still exist in tmpfs until reboot.
    edit('      [ -s $f ] || cat', '      cat')
    edit('    grep STATS $D/radio.out 2>/dev/null | tail -n 1 | cut -c1-240;', '    grep STATS $D/radio.out 2>/dev/null | tail -n 1;')
    edit('tail -n 150 $LOG', 'tail -n 220 $LOG')
    # photo is called once per OK and checked by the RTOS. Consume its exact
    # paths, without rescanning the directory or reselecting the file on send.
    edit('  $D/GRLAIRH preview "$SRC" "$DIR/PV.JPG" > /dev/null 2>&1',
         '  echo "$SRC" > "$D/source" || { echo none; return; }')
    edit(' > $D/photo\n', ' > $D/photo || { echo none; return; }\n')
    edit('  cmd_photo "$2" "$3" > /dev/null\n  L=$(cat $D/photo)', '''  read -r OK COUNT INDEX BYTES KIND REST < "$D/photo" || { echo busy; return; }
  L=$(cat "$D/photo")
  SRC=$(cat "$D/source")
  rm -f "$D/photo" "$D/source" "$D/PV.JPG"
  case "$3" in 0) WANT=J ;; 1) WANT=R ;; 2) WANT=B ;; *) echo busy; return ;; esac
  [ "$INDEX" = "$2" ] && [ "$KIND" = "$WANT" ] || { echo busy; return; }''')
    # Do preview extraction after returning to the camera. A missing preview
    # can use the current JPEG, never a thumbnail left by another request.
    edit('    ( OWLY_PEERS=', '''    ICON="$D/PV.JPG"
    ./GRLAIRH preview "$SRC" "$ICON" >/dev/null 2>&1 || rm -f "$ICON"
    [ -s "$ICON" ] || ICON="$SRC"
    if [ -f cancel ] || [ -f closing ]; then echo - > send.rc
    else
    ( OWLY_PREVIEW="$ICON" OWLY_PEERS=''')
    edit('echo $? > send.rc ) &', 'echo $? > send.rc ) &\n    fi')
    edit('    while [ ! -f send.rc ]; do\n      sleep 1', '''    while [ ! -f send.rc ]; do
      usleep 250000 2>/dev/null || sleep 1''')
    # "FileIcon N bytes" describes the invitation, not an upload.
    edit('grep " bytes$"', "grep -E '^[0-9]+ / [0-9]+ bytes$'")
    # A launched sender has not necessarily reached /Ask. The CLI records
    # when discovery, packing and writing the invitation have completed.
    edit('  st "P=wait S=0 T=0 R=0 I=$ID"', '  st "P=connect S=0 T=0 R=0 I=$ID"')
    edit('P=start|P=wait|P=send)', 'P=start|P=connect|P=pack|P=wait|P=send)')
    edit('  wait|send)', '  connect|pack|wait|send)')
    edit('        st "P=send S=0 T=0 R=0 I=$ID"', '''        st "P=send S=0 T=0 R=0 I=$ID"
      elif grep -q '^camera invited' send.err; then
        st "P=wait S=0 T=0 R=0 I=$ID"
      elif grep -q '^camera connect' send.err; then
        st "P=connect S=0 T=0 R=0 I=$ID"
      elif grep -q '^sending to ' send.err; then
        st "P=pack S=0 T=0 R=0 I=$ID"''')
    edit('    [ -s send.out ] || { [ -f $D/cancel ] || R=4; }', '''    if [ ! -s send.out ] && [ ! -f cancel ]; then
      if grep -q '^accepted' send.err; then R=10
      elif grep -q '^camera invited' send.err; then R=4
      elif grep -q '^camera connect' send.err; then R=9
      elif grep -q '^sending to ' send.err; then R=11
      elif grep -q '^owly: ' send.err; then R=9
      fi
    fi
    if [ "$R" = 3 ] && grep -q '^accepted' send.err; then R=10; fi''')
    edit('    grep -q "^declined" send.out && R=2', '''    grep -q "^declined" send.out && R=2
    grep '^camera ' send.err >> "$D/log"''')
    edit('    grep -q "^delivered" send.out && R=1', '''    if grep -q "^delivered" send.out; then
      R=1
      DIR=$(cat "$D/dir")
      if [ "$(cat "$DIR/LASTCH.TXT" 2>/dev/null)" != "$CH" ]; then
        echo "$CH" > "$DIR/LASTCH.NEW" && mv "$DIR/LASTCH.NEW" "$DIR/LASTCH.TXT"
      fi
    fi''')
    edit('    write_log\n    search_on', '''    grep '^FileIcon ' send.err >> "$D/log"
    rm -f "$D/PV.JPG"
    # A response confirms this peer even if the previous browse was interrupted.
    if [ "$R" = 1 ] || [ "$R" = 2 ]; then
      awk -F'"' -v id="$ID" '/"event":"receiver"/ {for(i=1;i<NF;i++) if($i=="id" && $(i+2)==id) line=$0} END{if(line) print line}' found.raw > last.peer
      cat last.peer >> found.raw
    fi
    write_log
    search_on''')
    edit('  : > $D/closing', '  : > $D/closing\n  rm -f "$D/PV.JPG"')
    return script


def main():
    source, binary, registry, out = map(Path, sys.argv[1:])
    out.mkdir()
    bundle = BUNDLE.read_text()
    controller = (HERE / "airdrop.c").read_text()
    for name, digest in re.findall(r"'([A-Z0-9.]+)': '([0-9a-f]{64})'", bundle):
        original = (source / name).read_bytes()
        expected = {
            'GRLAIR.SH': '5174420920e1c833baf33886798a8cf1f1a53c708174344ec18050177879ea14',
            'LICENSE.TXT': '2ae018aa7a2882fa1d5e9c96f64240f7f8082b212364a18d60b1214eb11b5660',
            'OWLY.BIN': '25c6bbc7acc2a6a904c439b5c815eef8f111db3f059cf792f22c024854ad4ee2',
        }.get(name, digest)
        if hashlib.sha256(original).hexdigest() != expected:
            raise ValueError(f"Wrong input file: {name}")
        target = out / name
        if name == 'GRLAIR.SH':
            target.write_text(radio(original.decode()))
        elif name == 'OWLY.BIN':
            shutil.copyfile(binary, target)
        elif name == 'LICENSE.TXT':
            notices = ['GR Mod replaces OWLY.BIN with owly b611c30 plus peer file and JP2 FileIcon support.']
            for license in ('jpeg-decoder-0.3.2/LICENSE-MIT', 'openjpeg-sys-1.0.12/vendor/LICENSE'):
                notices.extend([license, (registry / license).read_text()])
            target.write_bytes(original + ('\n\n' + '\n'.join(notices)).encode())
        else:
            target.write_bytes(original)
        actual = hashlib.sha256(target.read_bytes()).hexdigest()
        bundle = bundle.replace(digest, actual)
        controller = controller.replace(digest, actual)
    BUNDLE.write_text(bundle)
    (HERE / "airdrop.c").write_text(controller)


if __name__ == '__main__':
    main()
