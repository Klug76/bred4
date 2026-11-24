"""Bred4 visual sample for the Python grammar."""
from __future__ import annotations

import asyncio
from dataclasses import dataclass, field
from pathlib import Path


@dataclass
class Sample:
    name: str
    values: list[int] = field(default_factory=list)

    def total(self) -> int:
        return sum(v for v in self.values if v > 0)


async def read_lines(path: Path) -> list[str]:
    try:
        text = path.read_text(encoding="utf-8")
    except FileNotFoundError:
        return []
    else:
        return [line.rstrip() for line in text.splitlines()]


def main() -> None:
    sample = Sample("demo", [1, 2, -3, 4])
    fstring = f"{sample.name}: {sample.total():,}"
    raw = r"raw \n text"
    multi = """triple
quoted"""
    print(fstring, raw, multi)
    asyncio.run(read_lines(Path("README.md")))


if __name__ == "__main__":
    main()
