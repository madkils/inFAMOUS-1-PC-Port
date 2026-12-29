# -*- coding: utf-8 -*-
"""empacotar.py <pasta do pacote> <setup.exe>: launcher + zip do pacote no fim do exe (tamanho em 8 bytes + INF1BETA)."""
import hashlib, os, shutil, struct, sys, zipfile
src, dst = map(os.path.abspath, sys.argv[1:3]); shutil.copyfile(os.path.join(src, "inFamous 1.exe"), dst + ".part"); n0 = os.path.getsize(dst + ".part"); z0 = dst + ".zip"
with zipfile.ZipFile(z0, "w", zipfile.ZIP_DEFLATED, compresslevel=6) as z:
    for r, ds, fs in os.walk(src):
        ds.sort()
        if "work" in ds and r.endswith("app"): sys.exit("pacote já usado: monte de novo")
        for f in sorted(fs): p = os.path.join(r, f); z.write(p, os.path.relpath(p, src).replace("\\", "/"))
with open(dst + ".part", "ab") as o, open(z0, "rb") as i: shutil.copyfileobj(i, o, 1 << 20); o.write(struct.pack("<Q", os.path.getsize(z0)) + b"INF1BETA")
os.remove(z0); os.replace(dst + ".part", dst); print("%s  %.0f MB  sha256 %s" % (dst, os.path.getsize(dst) / 1e6, hashlib.sha256(open(dst, "rb").read()).hexdigest()))
