# Used by codegen_tree_diff.sh: compare two object files function by function,
# ignoring addresses, symbol names in references, and the hive_storage<void*, 0>
# template argument (the default storage) in function names.
# Compare two object files function by function, ignoring symbol names in
# references and the hive_storage<void*, 0ul> template argument in names.
import os,sys,re,subprocess
# LINE_IMMEDIATES=1: ignore the constant loaded into %edx, which is __LINE__ for
# assert's __assert_fail call (for programs built with assertions on).
LINES=os.environ.get("LINE_IMMEDIATES")=="1"
STRIP=re.compile(r",\s*(mmj::containers::detail::hive_storage<void\*, 0ul>|void)\s*(?=>)")
def funcs(o):
    out=subprocess.run(["objdump","-d","--no-show-raw-insn","-C",o],capture_output=True,text=True).stdout
    d={};cur=None
    for line in out.splitlines():
        m=re.match(r"^[0-9a-f]+ <(.*)>:$",line)
        if m:
            cur=STRIP.sub("",m.group(1)); cur=re.sub(r"\s*>",">",cur); d[cur]=[]; continue
        if cur and line.strip() and not line.startswith("Disassembly of section"):
            l=re.sub(r"^ *[0-9a-f]+:\s*","",line); l=re.sub(r"[0-9a-f]* ?<.*$","SYM",l); l=re.sub(r"#.*","",l).rstrip()
            if LINES: l=re.sub(r"^mov\s+\$0x[0-9a-f]+,%edx$","mov $LINE,%edx",l)
            d[cur].append(l)
    return d
a=funcs(sys.argv[1]); b=funcs(sys.argv[2])
diff=[k for k in a if k in b and a[k]!=b[k]]
oa=set(a)-set(b); ob=set(b)-set(a)
print(f"{len(a)} functions; identical {sum(1 for k in a if k in b and a[k]==b[k])}, differ {len(diff)}, unmatched {len(oa)}/{len(ob)}")
for k in diff[:10]: print("  differs:",k[:150])
for k in list(oa)[:5]: print("  only old:",k[:150])
for k in list(ob)[:5]: print("  only new:",k[:150])
