# W14 TOWN: run several build steps in ONE editor session (fewer br-job queue waits). Steps from data/steps.json:
#   ["build_mats.py", "build_structures.py", ...]   each runs with fresh globals; a failing step stops the chain.
import json, sys, traceback, unreal
HERE = 'C:/Users/confido_employee/ue_scripts/maps/town'
steps = json.load(open(HERE + '/data/steps.json'))
for s in steps:
    unreal.log('TOWNSTEP start %s' % s)
    try:
        f = HERE + '/' + s
        exec(compile(open(f).read(), f, 'exec'), {'__name__': '__main__', '__file__': f})
    except Exception:
        unreal.log_error('TOWNSTEP FAILED %s\n%s' % (s, traceback.format_exc()))
        raise
    unreal.log('TOWNSTEP done %s' % s)
unreal.log('TOWNSTEP_ALL_DONE')
