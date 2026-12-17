# W14 KIT (ue-py-gpu): import new props (skip existing) + manifest, then capture.py stills (_cap.json). Does NOT re-place or
# save KitTest (a br-test may be reading it).
import sys, runpy, traceback
HERE = "C:/Users/confido_employee/ue_scripts/maps/kit"
sys.path.insert(0, HERE)
import unreal
try:
    exec(open(HERE + "/import_props.py").read())
except Exception as _ex:
    unreal.log_error("KIT import_props failed: %s\n%s" % (_ex, traceback.format_exc()))
sys.argv = ["gen_manifest.py"]
runpy.run_path(HERE + "/gen_manifest.py", run_name="__main__")
unreal.log("KIT manifest regenerated")
exec(open(HERE + "/capture.py").read())
