# Validate both stages of each Slang shader using the same Vulkan SPIR-V
# front end as a typical shader runtime. No game files or GPU are needed.
import ctypes as C
from pathlib import Path
try:
    L = C.CDLL("libshaderc.so.1")
except OSError:
    print("SPIR-V compile skipped: system libshaderc.so.1 not available")
    raise SystemExit(0)
P=C.c_void_p
L.shaderc_compiler_initialize.argtypes=[]; L.shaderc_compiler_initialize.restype=P
L.shaderc_compile_into_spv.argtypes=[P,C.c_char_p,C.c_size_t,C.c_int,C.c_char_p,C.c_char_p,P]; L.shaderc_compile_into_spv.restype=P
L.shaderc_result_get_compilation_status.argtypes=[P]; L.shaderc_result_get_compilation_status.restype=C.c_int
L.shaderc_result_get_error_message.argtypes=[P]; L.shaderc_result_get_error_message.restype=C.c_char_p
L.shaderc_result_release.argtypes=[P];L.shaderc_compiler_release.argtypes=[P]
compiler=L.shaderc_compiler_initialize()
for path in Path('shared/shaders/presets/slug').glob('*.slang'):
 before,other=path.read_text().split('#pragma stage vertex')
 vertex,fragment=other.split('#pragma stage fragment')
 for index,code in enumerate((vertex,fragment)):
  source=(before+code).encode()
  result=L.shaderc_compile_into_spv(compiler,source,len(source),index,str(path).encode(),b'main',None)
  status=L.shaderc_result_get_compilation_status(result)
  err=L.shaderc_result_get_error_message(result)
  print(path,index,status,err)
  L.shaderc_result_release(result)
  assert status==0
L.shaderc_compiler_release(compiler)
