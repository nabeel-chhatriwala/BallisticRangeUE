# W14 KIT: import props (new / force) -> import modules -> manifest -> re-place the KitTest level (one editor session)
import sys, runpy, traceback
HERE = "C:/Users/confido_employee/ue_scripts/maps/kit"
sys.path.insert(0, HERE)
import unreal
try:
    exec(open(HERE + "/import_props.py").read())
except Exception as _ex:
    unreal.log_error("KIT import_props failed: %s\n%s" % (_ex, traceback.format_exc()))
exec(open(HERE + "/import_modules.py").read())
sys.argv = ["gen_manifest.py"]
runpy.run_path(HERE + "/gen_manifest.py", run_name="__main__")
unreal.log("KIT manifest regenerated")
exec(open(HERE + "/test_kit.py").read())
