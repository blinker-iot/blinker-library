"""Compile-only storage fixture; no upload, formatting, port or network commands."""
import json,os,subprocess,time,uuid,hashlib
from pathlib import Path
R=Path(__file__).resolve().parents[1]
def main():
 out=R/'build'/('esp8266-atomic-target-'+uuid.uuid4().hex);out.mkdir(parents=True)
 sketch=out/'sketch/CompileEsp8266AtomicBank';sketch.mkdir(parents=True)
 text=(R/'tests/arduino/CompileEsp8266AtomicBank/CompileEsp8266AtomicBank.ino').read_text()
 text=text.replace('<BlinkerV2/', '"'+(R/'src/BlinkerV2').as_posix()+'/').replace('.h>','.h"')
 (sketch/'CompileEsp8266AtomicBank.ino').write_text(text)
 for i,n in enumerate(['core/Crc32','core/SecureMemory','core/Utf8','identity/DeviceInstanceId','identity/DeviceInstanceIdStore','provisioning/WifiCredential','provisioning/WifiCredentialStore','arduino/ports/esp8266/Esp8266Storage']):
  (sketch/('source'+str(i)+'.cpp')).write_text('#include "'+(R/'src/BlinkerV2'/str(n+'.inc')).as_posix()+'"\n')
 cfg={'directories':{'data':'C:/Users/Administrator/Desktop/server/12.DeviceV2/.arduino-data','user':str(out/'user'),'downloads':str(out/'downloads')},'metrics':{'enabled':False},'build_cache':{'path':str(R/'build/esp8266-atomic-core-cache')}}
 for n in ['user','downloads','tmp']:(out/n).mkdir()
 (out/'cli.json').write_text(json.dumps(cfg))
 cli='C:/Program Files/Arduino IDE/resources/app/lib/backend/resources/arduino-cli.exe'
 linker=R/'tests/internal/esp8266_atomic_bank/eagle.flash.atomic.ld'
 hook='"{runtime.tools.python3.path}/python3" -I "{runtime.tools.cp}" "'+linker.as_posix()+'" "{build.path}/ld_h/local.eagle.flash.ld.h"'
 args=[cli,'compile','--jobs','1','--verbose','--config-file',str(out/'cli.json'),'--fqbn','esp8266:esp8266:generic:eesz=1M64,FlashMode=dout,FlashFreq=40,xtal=80,wipe=none','--build-path',str(out/'target'),'--build-property','compiler.cpp.extra_flags=-I'+(R/'src').as_posix()+' -I'+(R/'tests/arduino/CompileEsp8266AtomicBank').as_posix()+' -include '+(R/'tests/arduino/CompileEsp8266AtomicBank/Selection.h').as_posix(),'--build-property','recipe.hooks.linking.prelink.2.pattern='+hook,str(sketch)]
 env=os.environ.copy();env.update(TEMP=str(out/'tmp'),TMP=str(out/'tmp'))
 inputs={str(p.relative_to(R)):hashlib.sha256(p.read_bytes()).hexdigest() for p in list((R/'src/BlinkerV2/arduino/ports/esp8266').glob('Esp8266Atomic*.h'))+list((R/'tests/arduino/CompileEsp8266AtomicBank').glob('*'))+[linker,R/'src/BlinkerV2/arduino/ports/esp8266/Esp8266Storage.h',R/'src/BlinkerV2/arduino/ports/esp8266/Esp8266Storage.inc',Path(__file__)]}
 (out/'inputs.json').write_text(json.dumps(inputs,indent=2))
 print('OUTPUT',out,flush=True)
 with (out/'compile.log').open('xb') as f:r=subprocess.run(args,cwd=R,env=env,stdout=f,stderr=subprocess.STDOUT,timeout=600)
 record={'exitCode':r.returncode,'argv':args,'hardware':False,'formatOrMigrationExecuted':False,'ownedInputsUnchanged':all(hashlib.sha256((R/p).read_bytes()).hexdigest()==h for p,h in inputs.items()),'artifacts':[{'name':p.name,'bytes':p.stat().st_size,'sha256':hashlib.sha256(p.read_bytes()).hexdigest()} for p in (out/'target').glob('*') if p.suffix in ('.bin','.elf')]}
 nm=Path('C:/Users/Administrator/Desktop/server/12.DeviceV2/.arduino-data/packages/esp8266/tools/xtensa-lx106-elf-gcc/3.1.0-gcc10.3-e5f9fec/bin/xtensa-lx106-elf-nm.exe')
 elfs=list((out/'target').glob('*.elf'))
 if r.returncode==0 and len(elfs)==1:
  symbols=subprocess.check_output([str(nm),'-C',str(elfs[0])],text=True)
  (out/'symbols.txt').write_text(symbols)
  import re
  expected={'_FS_start':0x402eb000,'_FS_end':0x402f7000,'_EEPROM_start':0x402fb000,'_blinker_task_slot0':0x402f9000,'_blinker_task_slot1':0x402fa000}
  record['layoutMatched']=all(re.search(r'^%08x [A-Za-z] %s$'%(v,k),symbols,re.M) for k,v in expected.items())
  record['migrationEntryLinked']='explicitMigration()' in symbols
  record['compiled']=record['layoutMatched'] and record['migrationEntryLinked'] and record['ownedInputsUnchanged']
 else:record['compiled']=False
 (out/'result.json').write_text(json.dumps(record,indent=2));print('EXIT',r.returncode,flush=True);raise SystemExit(0 if record['compiled'] else 1)
if __name__=='__main__':main()
