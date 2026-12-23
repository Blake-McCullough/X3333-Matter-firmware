#!/usr/bin/env python3
"""Compress the web page reproducibly for embedding in the firmware."""
import gzip, pathlib, sys
data = pathlib.Path(sys.argv[1]).read_bytes()
out = gzip.compress(data, 9, mtime=0)
pathlib.Path(sys.argv[2]).write_bytes(out)
print(f"web page: {len(data)} -> {len(out)} bytes")
