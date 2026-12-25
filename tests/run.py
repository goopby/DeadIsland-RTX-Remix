"""Build the small D3D9 test scene and a stand-in for the Remix bridge, then run the built ../src/d3d9.dll against them without the game.
Checks for errors and leaked references. Run build.cmd in src first."""
import os,shutil,subprocess,sys,pathlib
H=pathlib.Path(__file__).resolve().parent;os.chdir(H)
vs=subprocess.check_output([os.environ['ProgramFiles(x86)']+r'\Microsoft Visual Studio\Installer\vswhere.exe','-latest','-property','installationPath'],text=True).strip()
pathlib.Path('_build.cmd').write_text('@call "%s\\VC\\Auxiliary\\Build\\vcvars32.bat" >nul\n@cl /nologo /O2 /MT /LD stub.cpp /link /def:stub.def /out:di_remix.dll || exit /b 1\n@cl /nologo /O2 /MT /EHsc test.cpp || exit /b 1\n'%vs)
if subprocess.call(str(H/'_build.cmd'),shell=True):sys.exit('build failed')
runs=[]
for name,ini in(('hud_off','start_mode=1\nhud=0\nlog_ms=200\n'),('defaults','start_mode=1\nlog_ms=50\n'),('fast_log','start_mode=1\nhud=0\nlog_ms=50\n')):
    d=H/('run_'+name);d.mkdir(exist_ok=True)
    for f in(H/'di_remix.dll',H/'test.exe',H.parent/'src'/'d3d9.dll'):shutil.copy(f,d)
    (d/'DI-camera.ini').write_text('[filter]\n'+ini);runs.append((name,subprocess.Popen([str(d/'test.exe'),'180','1'],cwd=d,stdout=subprocess.PIPE,stderr=subprocess.STDOUT,text=True)))
bad=0
for name,p in runs:
    try:o=p.communicate(timeout=60)[0]
    except subprocess.TimeoutExpired:p.kill();o='timed out'
    ok=p.returncode==0 and 'refs left 0' in o;bad|=not ok;print(name,'ok' if ok else 'FAILED',' '.join(o.split('\n')[-3:]))
sys.exit(bad)
