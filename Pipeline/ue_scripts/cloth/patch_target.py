# W9 MHCLOTH: (re)apply the 3 ADD-only hook lines to Human/BRHumanTarget.cpp (idempotent).  python3 patch_target.py <BRHumanTarget.cpp>
import sys
p = sys.argv[1]; s = open(p).read()
if "BRHumanCloth::ApplyToComponent" in s:
    print("already patched"); sys.exit(0)
a = '#include "Human/BRBodyPhysConfig.h"\n'
b = "\t\tBody->SetSkeletalMesh(M);\n\t}"
c = "\t\t\tC->SetSkeletalMesh(M);\n\t\t\tC->SetupAttachment(Body);"
assert s.count(a) == 1 and s.count(b) == 1 and s.count(c) == 1, "anchors changed: patch by hand"
s = s.replace(a, a + '#include "Human/BRHumanCloth.h"   // W9 MHCLOTH (ADD): clothing.json material overrides at spawn\n', 1)
s = s.replace(b, "\t\tBody->SetSkeletalMesh(M);\n\t\tBRHumanCloth::ApplyToComponent(this, Variant, Body);   // W9 MHCLOTH (ADD): before BLOOD / SLICE make their MIDs\n\t}")
s = s.replace(c, "\t\t\tC->SetSkeletalMesh(M);\n\t\t\tBRHumanCloth::ApplyToComponent(this, Variant, C);   // W9 MHCLOTH (ADD): before RegisterComponent / BLOOD / SLICE MIDs\n\t\t\tC->SetupAttachment(Body);")
open(p, "w").write(s); print("patched", p)
