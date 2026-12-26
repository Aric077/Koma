"""Writes the original icon, drawn by app/scripts/make_icon.py, as a Windows .ico. Usage: icon.py out.ico"""
import os, sys
if not os.path.exists(sys.argv[1]):
    sys.path.insert(0, "app/scripts"); sys.dont_write_bytecode = True
    from make_icon import render_master_icon
    render_master_icon(1024).save(sys.argv[1], sizes=[(n, n) for n in (16, 20, 24, 32, 40, 48, 64, 128, 256)])
