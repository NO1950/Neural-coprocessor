import urllib.request, os
dst=r"C:\Users\Administrator\Desktop\dlss5\10_upstream\neural-coprocessor-060"
urls={
 "build/ext/imgui/imgui.h":"https://raw.githubusercontent.com/ocornut/imgui/3912b3d9a9c1b3f17431aebafd86d2f40ee6e59c/imgui.h",
 "build/ext/imgui/imconfig.h":"https://raw.githubusercontent.com/ocornut/imgui/3912b3d9a9c1b3f17431aebafd86d2f40ee6e59c/imconfig.h",
 "build/ext/safetyhook/safetyhook-amalgamated-zydis.zip":"https://github.com/cursey/safetyhook/releases/download/v0.7.0/safetyhook-amalgamated-zydis.zip",
}
for rel,u in urls.items():
    p=os.path.join(dst,rel.replace("/",os.sep))
    os.makedirs(os.path.dirname(p),exist_ok=True)
    try:
        with urllib.request.urlopen(u,timeout=60) as r, open(p,"wb") as f:
            f.write(r.read())
        print("OK",rel,os.path.getsize(p))
    except Exception as e:
        print("FAIL",rel,e)
