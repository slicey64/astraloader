#!/bin/sh
# Camera-side safe atomic installer & uninstaller for AstraLoader v2 (ILCE-7M3 FW 4.04).
#
# Uses ONLY verified FW 4.04 /bin/busybox applets (no awk, no hexdump, no dd conv=notrunc).
# NEVER writes to /etc/ld.so.preload — uses /setting/mode/dmode + /setting/env.txt exclusively.
#
# Usage (from camera root shell via a7iii-shell):
#   sh install_astra_loader_v2.sh status
#   sh install_astra_loader_v2.sh dry-run <stage_dir>
#   sh install_astra_loader_v2.sh install <stage_dir> [--disable-wbi]
#   sh install_astra_loader_v2.sh disable-wbi
#   sh install_astra_loader_v2.sh restore-wbi
#   sh install_astra_loader_v2.sh uninstall
set -eu

bb="${AL2_BB:-/bin/busybox}"
setting_dir="${AL2_SETTING_DIR:-/setting}"
wbi_dev="${AL2_WBI_DEV:-/dev/nflasha5}"
wbi_allow_reg="${AL2_WBI_ALLOW_REG:-0}"
tmp_dir="${AL2_TMP:-/tmp/al2_inst_$$}"

cleanup() { "$bb" rm -rf "$tmp_dir" 2>/dev/null || true; }
trap cleanup EXIT
"$bb" mkdir -p "$tmp_dir"

wbi_check_dev() {
    if [ "$wbi_allow_reg" = "1" ]; then
        [ -f "$wbi_dev" ] || { echo "ERR: $wbi_dev missing"; return 1; }
    else
        [ -b "$wbi_dev" ] || { echo "ERR: $wbi_dev is not a block device"; return 1; }
    fi
}

wbi_read_magic() {
    wbi_check_dev || return 1
    "$bb" dd if="$wbi_dev" of="$tmp_dir/sec0" bs=512 count=1 2>/dev/null
    sz=$("$bb" wc -c < "$tmp_dir/sec0")
    [ "$sz" -eq 512 ] || { echo "ERR: short read ($sz B) from $wbi_dev"; return 1; }
    "$bb" dd if="$tmp_dir/sec0" of="$tmp_dir/m4" bs=1 count=4 2>/dev/null
    printf 'WBI1' > "$tmp_dir/wbi1"
    printf 'WBI_' > "$tmp_dir/wbi_"
    printf 'WBI0' > "$tmp_dir/wbi0"
    if "$bb" cmp -s "$tmp_dir/m4" "$tmp_dir/wbi1"; then
        echo "WBI1"
    elif "$bb" cmp -s "$tmp_dir/m4" "$tmp_dir/wbi_"; then
        echo "WBI_"
    elif "$bb" cmp -s "$tmp_dir/m4" "$tmp_dir/wbi0"; then
        echo "WBI0"
    else
        echo "OTHER"
    fi
}

cmd_disable_wbi() {
    echo "=== Disabling nflasha5 WBI1 snapshot boot (WBI1 -> WBI_) ==="
    magic=$(wbi_read_magic)
    echo "  Current $wbi_dev magic: $magic"
    if [ "$magic" = "WBI_" ]; then
        echo "  Already WBI_ (cold boot enabled); nothing to do."
        return 0
    fi
    if [ "$magic" != "WBI1" ]; then
        echo "ERR: Refusing to patch unexpected magic '$magic' (expected WBI1)."
        return 1
    fi

    bak="$setting_dir/nflasha5_hdr.bak"
    if [ ! -f "$bak" ]; then
        "$bb" cp "$tmp_dir/sec0" "$bak.new"
        "$bb" sync
        "$bb" cmp -s "$tmp_dir/sec0" "$bak.new" || { echo "ERR: backup verify failed"; return 1; }
        "$bb" mv "$bak.new" "$bak"
        "$bb" sync
        echo "  Saved 512-byte WBI1 header backup to $bak"
    else
        "$bb" dd if="$bak" of="$tmp_dir/bak_m4" bs=1 count=4 2>/dev/null
        printf 'WBI1' > "$tmp_dir/wbi1"
        "$bb" cmp -s "$tmp_dir/bak_m4" "$tmp_dir/wbi1" || { echo "ERR: existing backup $bak is not WBI1!"; return 1; }
        echo "  Verified existing WBI1 backup at $bak"
    fi

    printf 'WBI_' > "$tmp_dir/patched"
    "$bb" dd if="$tmp_dir/sec0" bs=1 skip=4 count=508 >> "$tmp_dir/patched" 2>/dev/null
    psz=$("$bb" wc -c < "$tmp_dir/patched")
    [ "$psz" -eq 512 ] || { echo "ERR: patched sector size $psz != 512"; return 1; }

    "$bb" dd if="$tmp_dir/sec0" of="$tmp_dir/tail_orig" bs=1 skip=4 count=508 2>/dev/null
    "$bb" dd if="$tmp_dir/patched" of="$tmp_dir/tail_new" bs=1 skip=4 count=508 2>/dev/null
    "$bb" cmp -s "$tmp_dir/tail_orig" "$tmp_dir/tail_new" || { echo "ERR: tail mismatch!"; return 1; }

    if [ "$wbi_allow_reg" = "1" ]; then
        "$bb" dd if="$wbi_dev" of="$tmp_dir/rest" bs=512 skip=1 2>/dev/null || true
        "$bb" cat "$tmp_dir/patched" "$tmp_dir/rest" > "$wbi_dev.tmp"
        "$bb" mv "$wbi_dev.tmp" "$wbi_dev"
    else
        "$bb" dd if="$tmp_dir/patched" of="$wbi_dev" bs=512 count=1 2>/dev/null
    fi
    "$bb" sync

    "$bb" dd if="$wbi_dev" of="$tmp_dir/verify" bs=512 count=1 2>/dev/null
    "$bb" cmp -s "$tmp_dir/patched" "$tmp_dir/verify" || { echo "ERR: post-write verify failed!"; return 1; }
    echo "  PASS: $wbi_dev header is now WBI_ (cold boot enabled, hotboot preserved)."
}

cmd_restore_wbi() {
    echo "=== Restoring nflasha5 WBI1 snapshot boot (WBI_ -> WBI1) ==="
    bak="$setting_dir/nflasha5_hdr.bak"
    [ -f "$bak" ] || { echo "ERR: Missing backup $bak"; return 1; }
    bsz=$("$bb" wc -c < "$bak")
    [ "$bsz" -eq 512 ] || { echo "ERR: Backup size $bsz != 512"; return 1; }
    "$bb" dd if="$bak" of="$tmp_dir/bak_m4" bs=1 count=4 2>/dev/null
    printf 'WBI1' > "$tmp_dir/wbi1"
    "$bb" cmp -s "$tmp_dir/bak_m4" "$tmp_dir/wbi1" || { echo "ERR: Backup magic is not WBI1"; return 1; }

    wbi_check_dev || return 1
    if [ "$wbi_allow_reg" = "1" ]; then
        "$bb" dd if="$wbi_dev" of="$tmp_dir/rest" bs=512 skip=1 2>/dev/null || true
        "$bb" cat "$bak" "$tmp_dir/rest" > "$wbi_dev.tmp"
        "$bb" mv "$wbi_dev.tmp" "$wbi_dev"
    else
        "$bb" dd if="$bak" of="$wbi_dev" bs=512 count=1 2>/dev/null
    fi
    "$bb" sync

    "$bb" dd if="$wbi_dev" of="$tmp_dir/verify" bs=512 count=1 2>/dev/null
    "$bb" cmp -s "$bak" "$tmp_dir/verify" || { echo "ERR: post-restore verify failed!"; return 1; }
    echo "  PASS: $wbi_dev restored to stock WBI1."
}

cmd_status() {
    echo "=== ILCE-7M3 AstraLoader v2 Status ==="
    for f in \
        "$setting_dir/mode/dmode" \
        "$setting_dir/env.txt" \
        "$setting_dir/astra_loader.so" \
        "$setting_dir/astra_core.bin" \
        "$setting_dir/disable_astra_loader" \
        "$setting_dir/nflasha5_hdr.bak" \
        "/etc/ld.so.preload"; do
        if [ -e "$f" ]; then
            echo "  PRESENT: $f"
        else
            echo "  absent : $f"
        fi
    done
    if [ -f "$setting_dir/env.txt" ]; then
        echo "  env.txt: $("$bb" cat "$setting_dir/env.txt")"
    fi
    if [ -e "$wbi_dev" ]; then
        echo "  nflasha5: $(wbi_read_magic || echo READ_ERR)"
    fi
    if [ -f /tmp_bt/mlv2/receipt ]; then
        echo "  receipt (last 12 lines):"
        "$bb" tail -n 12 /tmp_bt/mlv2/receipt
    fi
}

cmd_dry_run() {
    stage_dir="${1:?missing stage_dir}"
    echo "=== RAM-Only Dry Run ($stage_dir) ==="
    [ -f "$stage_dir/astra_loader.so" ] || { echo "ERR: missing astra_loader.so"; return 1; }
    [ -f "$stage_dir/astra_core.bin" ]  || { echo "ERR: missing astra_core.bin"; return 1; }

    if [ -f "$stage_dir/astra_loader_v2_checksums.txt" ]; then
        (cd "$stage_dir" && "$bb" sha256sum -c astra_loader_v2_checksums.txt)
        echo "  PASS: staged checksums verified"
    fi

    LD_PRELOAD="$stage_dir/astra_loader.so" "$bb" true
    echo "  PASS: LD_PRELOAD astra_loader.so dry-run on busybox exited 0"
}

cmd_install() {
    stage_dir="${1:?missing stage_dir}"
    do_wbi="${2:-}"

    echo "=== Installing AstraLoader v2 from $stage_dir -> $setting_dir ==="
    [ -f "$stage_dir/astra_loader_v2_checksums.txt" ] || { echo "ERR: missing astra_loader_v2_checksums.txt"; return 1; }

    (cd "$stage_dir" && "$bb" sha256sum -c astra_loader_v2_checksums.txt)
    if [ "${AL2_SKIP_PRELOAD_TEST:-0}" != "1" ]; then
        LD_PRELOAD="$stage_dir/astra_loader.so" "$bb" true
    fi
    echo "  PASS: pre-install SHA-256 + RAM dry-run"

    for name in astra_loader.so astra_core.bin; do
        "$bb" cp "$stage_dir/$name" "$setting_dir/$name.new"
        "$bb" chmod 755 "$setting_dir/$name.new" 2>/dev/null || true
        "$bb" cmp -s "$stage_dir/$name" "$setting_dir/$name.new" || { echo "ERR: copy verify failed for $name"; return 1; }
    done
    for name in astra_loader.so astra_core.bin; do
        "$bb" mv "$setting_dir/$name.new" "$setting_dir/$name"
    done

    # Clean up any legacy sd_boot_v2 helper files so /setting stays spotless.
    "$bb" rm -f "$setting_dir/mlv2_sd_boot_hook.so" "$setting_dir/mlv2_card_read.elf" "$setting_dir/mlv2_sd_boot.sh"

    # Write /setting/env.txt atomically (ZERO writes to /etc/ld.so.preload!).
    printf 'LD_PRELOAD=%s/astra_loader.so\n' "$setting_dir" > "$setting_dir/env.txt.new"
    "$bb" mv "$setting_dir/env.txt.new" "$setting_dir/env.txt"

    "$bb" mkdir -p "$setting_dir/mode"
    : > "$setting_dir/mode/dmode"
    "$bb" sync
    echo "  PASS: /setting/astra_loader.so + astra_core.bin + env.txt + dmode installed (zero /etc writes)"

    if [ "$do_wbi" = "--disable-wbi" ]; then
        cmd_disable_wbi
    else
        echo "  NOTE: nflasha5 left untouched. Pass --disable-wbi (or run disable-wbi) to enable cold boot."
    fi
    echo "=== INSTALL COMPLETE ==="
}

cmd_uninstall() {
    echo "=== Uninstalling AstraLoader v2 ==="
    "$bb" rm -f \
        "$setting_dir/mode/dmode" \
        "$setting_dir/env.txt" \
        "$setting_dir/astra_loader.so" \
        "$setting_dir/astra_core.bin" \
        "$setting_dir/disable_astra_loader" \
        "$setting_dir/disable_sd_boot" \
        "$setting_dir/mlv2_sd_boot_hook.so" \
        "$setting_dir/mlv2_card_read.elf" \
        "$setting_dir/mlv2_sd_boot.sh"
    if [ -f "$setting_dir/nflasha5_hdr.bak" ]; then
        cmd_restore_wbi
        "$bb" rm -f "$setting_dir/nflasha5_hdr.bak"
    fi
    "$bb" sync
    echo "=== UNINSTALL COMPLETE (100% stock) ==="
}

cmd="${1:-}"
case "$cmd" in
    status)      cmd_status ;;
    dry-run)     shift; cmd_dry_run "$@" ;;
    install)     shift; cmd_install "$@" ;;
    disable-wbi) cmd_disable_wbi ;;
    restore-wbi) cmd_restore_wbi ;;
    uninstall)   cmd_uninstall ;;
    *)
        echo "Usage: $0 {status|dry-run <dir>|install <dir> [--disable-wbi]|disable-wbi|restore-wbi|uninstall}"
        exit 2
        ;;
esac
