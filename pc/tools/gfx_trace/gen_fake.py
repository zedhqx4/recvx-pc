#!/usr/bin/env python3
"""Genera fakegl.c: cada puntero de pc_gl.h apunta a una funcion que registra la llamada (nombre y argumentos) en la traza."""
import re,sys
hdr=open(sys.argv[1]).read()
fs=re.findall(r'X\(([\w\s\*]+?),\s*(\w+),\s*\((.*?)\)\)\s*\\?',hdr)
o=['#include <stdio.h>\n#include <stdlib.h>\n#include <string.h>\n#include <stdint.h>\n#include "pc_gl.h"\n',
'FILE* trace; static unsigned next_id=100; static unsigned long long fnv(const void*p,size_t n){const unsigned char*c=p;unsigned long long h=1469598103934665603ULL;while(n--){h^=*c++;h*=1099511628211ULL;}return h;}\n',
'#define PC_GL_DEFINE(ret, name, args) PFN_pc_##name pc_##name;\nPC_GL_FUNCS(PC_GL_DEFINE)\n#undef PC_GL_DEFINE\n']
def log(name,params):
    parts=[]
    for t,n in params:
        if '*' in t: parts.append(f'(void)0; fprintf(trace,"%s",{n}?"P":"0")')
        elif 'GLfloat' in t or 'GLdouble' in t: parts.append(f'fprintf(trace,"%g",(double){n})')
        else: parts.append(f'fprintf(trace,"%lld",(long long){n})')
    return parts
for r,n,a in fs:
    r=r.strip(); a=a.strip()
    params=[] if a=='void' else [tuple(re.match(r'(.*?)(\w+)$',p.strip()).groups()) for p in a.split(',')]
    body=f'static {r} fake_{n}({a}) {{\n  fprintf(trace,"{n}(");\n'
    for i,(t,nm) in enumerate(log(n,params) and params):
        pass
    ps=log(n,params)
    for i,p in enumerate(ps):
        if i: body+='  fputc(\',\',trace);\n'
        body+='  '+p+';\n'
    extra=''
    if n=='glBufferSubData': extra='  fprintf(trace,",h=%llx",fnv(data,(size_t)size));\n'
    body+=extra+'  fprintf(trace,")\\n");\n'
    if n in('glGenTextures','glGenFramebuffers','glGenVertexArrays','glGenBuffers','glGenQueries'):
        v=params[1][1]; body+=f'  for(int i=0;i<(int)n;i++) {v}[i]=next_id++;\n'
    elif n in('glCreateShader','glCreateProgram'): body+='  return next_id++;\n'
    elif n=='glGetShaderiv': body+='  *v = getenv("FAKE_SHADER_FAIL") ? 0 : 1;\n'
    elif n=='glGetProgramiv': body+='  { static int calls; const char* e = getenv("FAKE_LINK_AFTER"); calls++; *v = (getenv("FAKE_LINK_FAIL") || (e && calls > atoi(e))) ? 0 : 1; }\n'
    elif n in('glGetShaderInfoLog','glGetProgramInfoLog'): body+='  if(len)*len=0;\n'
    elif n=='glGetUniformLocation': body+='  return (GLint)(fnv(name,strlen(name))%1000);\n'
    elif n=='glCheckFramebufferStatus': body+='  { static int calls; const char* e = getenv("FAKE_FBO_FAIL"); const char* at = getenv("FAKE_FBO_AT"); calls++; if (e && calls <= atoi(e)) return 0x8CD6; if (at && calls == atoi(at)) return 0x8CD6; return 0x8CD5; }\n'
    elif n=='glGetError': body+='  return 0;\n'
    elif n=='glGetString': body+='  return (const GLubyte*)"fake";\n'
    elif n=='glGetIntegerv': body+='  *data=0;\n'
    elif n=='glGetQueryObjectiv': body+='  *params=1;\n'
    elif n=='glGetQueryObjectui64v': body+='  *params=0;\n'
    elif r!='void': body+=f'  return ({r})0;\n'
    body+='}\n'
    o.append(body)
o.append('int pcGlLoad(void){\n')
for r,n,a in fs: o.append(f'  pc_{n}=fake_{n};\n')
o.append('  return 1;\n}\n')
open(sys.argv[2],'w').write(''.join(o))
