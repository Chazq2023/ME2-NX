/* The disassembly of a whole guest image as text, one line an instruction ("82A7E000<TAB>lwz r11,7636(r3)"), with the
 * SDK's own disassembler (sdk/thirdparty/disasm), the one that writes the comments of the generated code. Built and used
 * by tools/me2nx_listing_index.py --image: the program can be read before (and without) a run of the code generator.
 *
 *   ppc_listing <image> <base> <from> <to>          addresses in hexadecimal */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "dis-asm.h"
#include "ppc-inst.h"

#define XENON (0x1 | 0x4 | 0x4000 | 0x8000000 | 0x200 | 0x1000000 | 0x10000) /* sdk/src/codegen/ppc/disasm.cpp */

int main(int argc, char** argv) {
  if (argc != 5) return fprintf(stderr, "usage: ppc_listing <image> <base> <from> <to>\n"), 2;
  const unsigned long base = strtoul(argv[2], 0, 16), from = strtoul(argv[3], 0, 16), to = strtoul(argv[4], 0, 16);
  FILE* f = fopen(argv[1], "rb");
  if (!f) return perror(argv[1]), 1;
  fseek(f, 0, SEEK_END);
  const long size = ftell(f);
  rewind(f);
  unsigned char* image = malloc((size_t)size);
  if (!image || fread(image, 1, (size_t)size, f) != (size_t)size) return perror("read"), 1;
  fclose(f);
  struct disassemble_info info;
  memset(&info, 0, sizeof info);
  INIT_DISASSEMBLE_INFO(info, stdout, fprintf);
  info.arch = bfd_arch_powerpc;
  info.endian = BFD_ENDIAN_BIG;
  info.private_data = (void*)(size_t)XENON;
  info.buffer = image;
  info.buffer_vma = base;
  info.buffer_length = (int)size;
  static char out[1 << 20];
  setvbuf(stdout, out, _IOFBF, sizeof out);
  for (unsigned long pc = from; pc < to; pc += 4) {
    ppc_insn insn;
    memset(&insn, 0, sizeof insn);
    decode_insn_ppc(pc, &info, &insn);
    printf(insn.op_str[0] ? "%08lX\t%s %s\n" : "%08lX\t%s\n", pc, insn.opcode ? insn.opcode->name : ".long", insn.op_str);
  }
  return 0;
}
