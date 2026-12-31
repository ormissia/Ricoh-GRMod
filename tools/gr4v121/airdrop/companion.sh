#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
# Build in a fresh work directory, never on the SD card.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
source_dir=${1:?Original GRLife Pro 2.24.0 GR IV HDF AIRDROP directory}
mkdir "${2:?New build directory}"
work=$(cd "$2" && pwd)
git clone -q https://github.com/t4t5/owly.git "$work/owly"
(
  cd "$work/owly"
  git checkout -q --detach b611c3024924cf9fa20a048dfeaaafd3ce1e39c2
  git apply "$here/owly.patch"
  cp "$here/preview.rs" crates/owly-cli/src/
  # cc-rs passes a GNU target triple that Zig cannot parse.
  cat > "$work/cc" <<'EOF'
#!/bin/bash
args=()
for a in "$@"; do
  case "$a" in --target=*|-march=*|-mcpu=*|-mfloat-abi=*|-mfpu=*|-nostdlibinc) continue;; esac
  args+=("$a")
done
exec zig cc -target arm-linux-musleabihf -mcpu=cortex_a9 "${args[@]}"
EOF
  printf '#!/bin/sh\nexec zig ar "$@"\n' > "$work/ar"
  chmod +x "$work/cc" "$work/ar"
  export CC_armv7_unknown_linux_musleabihf="$work/cc" AR_armv7_unknown_linux_musleabihf="$work/ar"
  export CARGO_TARGET_ARMV7_UNKNOWN_LINUX_MUSLEABIHF_LINKER=rust-lld
  export CARGO_PROFILE_RELEASE_STRIP=true CARGO_PROFILE_RELEASE_OPT_LEVEL=s CARGO_PROFILE_RELEASE_PANIC=abort
  cargo build --locked --release --target armv7-unknown-linux-musleabihf -p owly-cli
)
registry="${CARGO_HOME:-$HOME/.cargo}/registry/src/index.crates.io-1949cf8c6b5b557f"
python3 "$here/prepare.py" "$source_dir" "$work/owly/target/armv7-unknown-linux-musleabihf/release/owly" "$registry" "$work/AIRDROP"
python3 "$here/build.py"
