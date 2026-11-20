import os
#!/usr/bin/env python3
"""gen_register.py <out.c> <jobmod name>... : a register_mods.c with only the named job modules, taken verbatim
from the generated jobmods_register.c (same image ids and signatures as the title's startup)."""
import re, sys
S = os.environ.get("I2_SPIKE_ROOT") or str(__import__("pathlib").Path(__file__).resolve().parents[5])
src = open(S + '/infamous2-port/work/port/spu/jobmods_register.c').read()
out, mods = sys.argv[1], sys.argv[2:]
blocks = re.findall(r'(    \{ static const uint8_t sig\[16\][^}]*\}[;]?\n.*?\}.*?\n)', src, re.S)
body = []
for m in mods:
    pat = re.compile(r'    \{ static const uint8_t sig\[16\] = \{[^}]*\};\n\s*spu_begin_image\((\d+)\); %s_spu_recomp_register\(\);\n\s*spu_overlay_register_sig\(sig, \d+\); \}[^\n]*\n' % re.escape(m))
    mm = pat.search(src)
    if not mm:
        sys.exit('no registration block for ' + m)
    body.append(mm.group(0))
decl = '\n'.join('extern void %s_spu_recomp_register(void);' % m for m in mods)
open(out, 'w').write('#include <stdint.h>\nextern void spu_begin_image(int image_id);\n'
                     'extern void spu_overlay_register_sig(const uint8_t sig[16], int image_id);\n%s\n\n'
                     'void register_selected_jobmods(void)\n{\n%s}\n' % (decl, ''.join(body)))
print('wrote', out, mods)
