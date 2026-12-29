# -*- coding: utf-8 -*-
"""O exe do motor para a beta: a mesma versão testada; só mudam textos ("inFAMOUS 2" -> "inFAMOUS 1", mesmo tamanho), os caminhos
da pasta de quem compilou e o ícone. Nenhuma instrução muda."""
import ctypes, os, struct, sys
from ctypes import wintypes as W
def patch(exe, ico=None):
    b = bytearray(open(exe, "rb").read()); n = 0
    for old, new in ((b"inFAMOUS 2", b"inFAMOUS 1"), ("inFAMOUS 2".encode("utf-16le"), "inFAMOUS 1".encode("utf-16le"))):
        i = b.find(old)
        while i >= 0: b[i:i + len(old)] = new; n += 1; i = b.find(old, i + 1)
    low = bytes(b).lower()
    base = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))).lower().encode("utf-8") + b"\\"   # a pasta de quem compilou
    for root in (base, base.replace(b"\\", b"/")):
        i = low.find(root)
        while i >= 0:
            e = b.index(0, i); rest = bytes(b[i + len(root):e]); b[i:e] = rest + b"\0" * (e - i - len(rest)); n += 1; i = low.find(root, e)
    open(exe, "wb").write(b)
    if ico and os.path.isfile(ico): icon(exe, ico)
    print("  exe: %d textos trocados, ícone %s" % (n, "novo" if ico and os.path.isfile(ico) else "NÃO colocado"))
def icon(exe, ico):
    d = open(ico, "rb").read(); cnt = struct.unpack_from("<H", d, 4)[0]; k = ctypes.WinDLL("kernel32", use_last_error=True)
    k.BeginUpdateResourceW.restype = W.HANDLE; k.BeginUpdateResourceW.argtypes = [W.LPCWSTR, W.BOOL]
    k.UpdateResourceW.argtypes = [W.HANDLE, ctypes.c_void_p, ctypes.c_void_p, W.WORD, ctypes.c_char_p, W.DWORD]; k.EndUpdateResourceW.argtypes = [W.HANDLE, W.BOOL]
    h = k.BeginUpdateResourceW(exe, False)
    if not h: raise ctypes.WinError(ctypes.get_last_error())
    grp = struct.pack("<HHH", 0, 1, cnt)
    for i in range(cnt):
        w, hh, c, r, pl, bpp, size, off = struct.unpack_from("<BBBBHHII", d, 6 + 16 * i); grp += struct.pack("<BBBBHHIH", w, hh, c, r, pl, bpp, size, i + 1)
        if not k.UpdateResourceW(h, 3, i + 1, 1033, d[off:off + size], size): raise ctypes.WinError(ctypes.get_last_error())
    if not k.UpdateResourceW(h, 14, 1, 1033, grp, len(grp)) or not k.EndUpdateResourceW(h, False): raise ctypes.WinError(ctypes.get_last_error())
if __name__ == "__main__": patch(sys.argv[1], sys.argv[2] if len(sys.argv) > 2 else None)
