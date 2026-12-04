/* writes a copy of a module with a malformed module flags note, for the hostile-input cases of module-isolation.qtest
   (qore#8402)

   Usage: isonote <module> <output> <variant>; the variants change the first "Qore" note (QORE_MODULE_FLAGS_NOTE_TYPE)
   of the module, or the note segment that has it:
   - namesz: the size of its name is 0xfffffff0
   - descsz: the size of its description is 0xfffffff0
   - truncated: the segment ends in its name
   - align8: the alignment of the segment is 8 bytes (as when a linker merges it with .note.gnu.property)
   - zeros: the notes of the segment before it are zeroed (empty notes, which the scan must step over a bounded number
     of times)
   - class32: the module is marked as a 32-bit ELF file (in a 64-bit process): Qore refuses it before dlopen(), as
     musl's dynamic loader would read its headers as its own and map it
   - otherdata: the module is marked with the other byte order: Qore refuses it likewise
   Exits with 0 if the copy was written, 1 on errors, 2 if the module has no such note.

   Copyright (C) 2026 Qore Technologies, s.r.o.  MIT license (see the module sources of this directory).
*/

#include <elf.h>
#include <link.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define QORE_NOTE_TYPE 0x464d4151u

static unsigned char* read_file(const char* path, size_t* size) {
    FILE* f = fopen(path, "rb");
    if (!f) {
        perror(path);
        return NULL;
    }
    if (fseek(f, 0, SEEK_END) || (long)(*size = (size_t)ftell(f)) < 0 || fseek(f, 0, SEEK_SET)) {
        perror(path);
        fclose(f);
        return NULL;
    }
    unsigned char* buf = malloc(*size ? *size : 1);
    if (!buf || fread(buf, 1, *size, f) != *size) {
        perror(path);
        free(buf);
        fclose(f);
        return NULL;
    }
    fclose(f);
    return buf;
}

int main(int argc, char* argv[]) {
    if (argc != 4) {
        fprintf(stderr, "usage: %s <module> <output> <variant>\n", argv[0]);
        return 1;
    }
    size_t size;
    unsigned char* buf = read_file(argv[1], &size);
    if (!buf) {
        return 1;
    }
    if (size < sizeof(ElfW(Ehdr))) {
        fprintf(stderr, "%s: not an ELF file\n", argv[1]);
        return 1;
    }
    ElfW(Ehdr)* eh = (ElfW(Ehdr)*)buf;
    if (eh->e_phoff > size || (size_t)eh->e_phnum * sizeof(ElfW(Phdr)) > size - eh->e_phoff) {
        fprintf(stderr, "%s: bad program headers\n", argv[1]);
        return 1;
    }
    ElfW(Phdr)* ph = (ElfW(Phdr)*)(buf + eh->e_phoff);
    ElfW(Phdr)* seg = NULL;
    size_t note = 0;
    for (unsigned i = 0; i < eh->e_phnum && !seg; ++i) {
        if (ph[i].p_type != PT_NOTE || ph[i].p_offset > size || ph[i].p_filesz > size - ph[i].p_offset) {
            continue;
        }
        size_t align = ph[i].p_align == 8 ? 8 : 4;
        size_t pos = 0, len = ph[i].p_filesz;
        while (len - pos >= 12) {
            uint32_t hdr[3];
            memcpy(hdr, buf + ph[i].p_offset + pos, sizeof(hdr));
            size_t desc = (pos + 12 + hdr[0] + align - 1) & ~(align - 1);
            size_t next = (desc + hdr[1] + align - 1) & ~(align - 1);
            if (hdr[0] == 5 && hdr[2] == QORE_NOTE_TYPE && pos + 17 <= len
                    && !memcmp(buf + ph[i].p_offset + pos + 12, "Qore", 5)) {
                seg = &ph[i];
                note = pos;
                break;
            }
            if (next <= pos || next > len) {
                break;
            }
            pos = next;
        }
    }
    if (!seg) {
        fprintf(stderr, "%s: no module flags note\n", argv[1]);
        return 2;
    }
    unsigned char* n = buf + seg->p_offset + note;
    const char* v = argv[3];
    if (!strcmp(v, "namesz")) {
        uint32_t x = 0xfffffff0u;
        memcpy(n, &x, sizeof(x));
    } else if (!strcmp(v, "descsz")) {
        uint32_t x = 0xfffffff0u;
        memcpy(n + 4, &x, sizeof(x));
    } else if (!strcmp(v, "truncated")) {
        seg->p_filesz = note + 14;
        seg->p_memsz = note + 14;
    } else if (!strcmp(v, "align8")) {
        if (seg->p_align == 8) {
            fprintf(stderr, "%s: the note segment is already aligned to 8 bytes\n", argv[1]);
            return 2;
        }
        seg->p_align = 8;
    } else if (!strcmp(v, "zeros")) {
        if (!note) {
            fprintf(stderr, "%s: no note before the module flags note\n", argv[1]);
            return 2;
        }
        memset(buf + seg->p_offset, 0, note);
    } else if (!strcmp(v, "class32")) {
        eh->e_ident[EI_CLASS] = ELFCLASS32;
    } else if (!strcmp(v, "otherdata")) {
        eh->e_ident[EI_DATA] = eh->e_ident[EI_DATA] == ELFDATA2LSB ? ELFDATA2MSB : ELFDATA2LSB;
    } else {
        fprintf(stderr, "unknown variant: %s\n", v);
        return 1;
    }
    FILE* f = fopen(argv[2], "wb");
    if (!f || fwrite(buf, 1, size, f) != size || fclose(f)) {
        perror(argv[2]);
        return 1;
    }
    free(buf);
    return 0;
}
