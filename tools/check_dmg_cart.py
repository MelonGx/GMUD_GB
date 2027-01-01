"""Reject a DMG ROM that cannot fit the chosen 512 KiB MBC1 cartridge."""

import re
import sys
from pathlib import Path


ROM_BANKS = 32
ROM_BANK_SIZE = 0x4000
EXPECTED_SIZE = ROM_BANKS * ROM_BANK_SIZE
EXPECTED_HEADER = {
    0x143: 0x00,  # DMG mode
    0x147: 0x03,  # MBC1 + RAM + battery
    0x148: 0x04,  # 512 KiB / 32 ROM banks
    0x149: 0x02,  # 8 KiB / 1 RAM bank
}
CODE_BANK = re.compile(r"DEF [sl]__CODE_(\d+) 0x[0-9A-Fa-f]+$")


def without_comments(text: str) -> str:
    text = re.sub(r"/\*.*?\*/", "", text, flags=re.DOTALL)
    return re.sub(r"//[^\n]*", "", text)


def main() -> int:
    if len(sys.argv) != 4:
        print("usage: check_dmg_cart.py ROM NOI SRC_DIR", file=sys.stderr)
        return 2

    rom_path, noi_path, src_dir = map(Path, sys.argv[1:])
    rom = rom_path.read_bytes()
    errors = []

    if len(rom) != EXPECTED_SIZE:
        errors.append(
            f"ROM size {len(rom)} bytes; MBC1 target requires exactly "
            f"{EXPECTED_SIZE} bytes ({ROM_BANKS} banks)"
        )
    for offset, expected in EXPECTED_HEADER.items():
        actual = rom[offset] if len(rom) > offset else None
        if actual != expected:
            shown = "missing" if actual is None else f"0x{actual:02X}"
            errors.append(
                f"header 0x{offset:03X} is {shown}; expected 0x{expected:02X}"
            )

    banks = set()
    for line in noi_path.read_text(encoding="ascii", errors="replace").splitlines():
        match = CODE_BANK.fullmatch(line.strip())
        if match:
            banks.add(int(match.group(1)))
    if not banks:
        errors.append(f"no CODE bank definitions found in {noi_path}")
    high_banks = sorted(bank for bank in banks if bank >= ROM_BANKS)
    if high_banks:
        errors.append(
            "linked CODE banks exceed MBC1 512 KiB range: "
            + ", ".join(map(str, high_banks))
        )

    if not src_dir.is_dir():
        errors.append(f"source directory missing: {src_dir}")
    else:
        files = sorted(src_dir.glob("*.c")) + sorted(src_dir.glob("*.h"))
        for path in files:
            code = without_comments(
                path.read_text(encoding="utf-8", errors="replace")
            )
            for match in re.finditer(
                r"\b(SWITCH_RAM(?:_[A-Za-z0-9]+)?)\s*\(\s*([^)]*)\s*\)",
                code,
            ):
                if (match.group(1) not in ("SWITCH_RAM", "SWITCH_RAM_MBC1")
                        or match.group(2).strip() not in ("0", "0x00")):
                    errors.append(
                        f"{path}: SRAM bank selection must stay at bank 0: "
                        + match.group(0)
                    )
            for match in re.finditer(r"\brRAMB\s*=\s*([^;]+);", code):
                if match.group(1).strip() not in ("0", "0x00"):
                    errors.append(
                        f"{path}: MBC1 SRAM bank register must stay at 0: "
                        + match.group(0)
                    )
            if "SWITCH_4_32_MODE_MBC1" in code:
                errors.append(f"{path}: 32 KiB SRAM mode is forbidden")

        main_code = without_comments((src_dir / "main.c").read_text(
            encoding="utf-8", errors="replace"
        )) if (src_dir / "main.c").is_file() else ""
        if "SWITCH_16_8_MODE_MBC1" not in main_code:
            errors.append(f"{src_dir / 'main.c'}: MBC1 8 KiB SRAM mode not selected")

    if errors:
        for error in errors:
            print(f"check_dmg_cart: FAIL {error}", file=sys.stderr)
        return 1

    print(
        f"check_dmg_cart: OK {len(rom)} bytes, MBC1+RAM+battery, "
        f"8 KiB SRAM, highest CODE bank {max(banks)}"
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
