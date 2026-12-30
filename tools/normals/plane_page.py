"""Gather every rock's views.json for the viewer page. Usage: python plane_page.py <out_dir>"""
import glob, json, os, shutil, sys
out = sys.argv[1]
views = {os.path.relpath(f, out).split(os.sep)[0]: json.load(open(f)) for f in glob.glob(os.path.join(out, "*", "plane", "views.json"))}
open(os.path.join(out, "plane.js"), "w").write("const PLANE=" + json.dumps(views) + ";")
shutil.copy(os.path.join(os.path.dirname(os.path.abspath(__file__)), "plane.html"), os.path.join(out, "plane.html"))
