#!/usr/bin/env bash
# PS4 fork: builds the LLVM 21.1.8 profile runtime (compiler-rt lib/profile) for the console,
# for build_ps4.py --pgo-generate. Source: compiler-rt-21.1.8.src.tar.xz from the llvm-project
# release page, unpacked in $P2_PS4_BUILD/src/compiler-rt-dl. Output: $P2_PS4_BUILD/profile-rt.
export P2_PS4_BUILD="${P2_PS4_BUILD:-$HOME/portal2ps4-build}"
cd "$(dirname "$0")/../.."; . tools/ps4/env.sh >/dev/null
SRC=$P2_PS4_BUILD/src/compiler-rt-dl/compiler-rt-21.1.8.src
OUT=$P2_PS4_BUILD/profile-rt; mkdir -p $OUT; rm -f $OUT/*.o
for f in InstrProfiling InstrProfilingBuffer InstrProfilingFile InstrProfilingInternal InstrProfilingMerge InstrProfilingMergeFile InstrProfilingNameVar InstrProfilingPlatformLinux InstrProfilingUtil InstrProfilingValue InstrProfilingVersionVar InstrProfilingWriter; do
  $PS4_CC $PS4_BASE_FLAGS -isystem $OPENORBIS/usr/include -O2 -fPIC -w -I$SRC/include -I$SRC/lib/profile \
    -DCOMPILER_RT_HAS_ATOMICS=1 -U__ORBIS__ $([ $f = InstrProfilingUtil ] && echo -U__FreeBSD__) -c $SRC/lib/profile/$f.c -o $OUT/$f.o 2>&1 | grep -E "error" | head -5
done
ls $OUT
cat > $OUT/runtime_c.c <<'C'
/* InstrProfilingRuntime.cpp in C: the runtime's marker variable and its initialisation. */
int __llvm_profile_runtime;
void __llvm_profile_initialize(void);
__attribute__((constructor)) static void initialize(void) { __llvm_profile_initialize(); }
/* No uname on the console: the %h filename pattern is never used. */
int lprofGetHostName(char *Name, int Len) { (void)Len; if (Name) Name[0] = 0; return -1; }
/* The runtime's API is hidden in game.so: exported entry points for the eboot's writer
   (runtime/ps4/main_ps4.c, found through game.so's dynamic symbols). */
int __llvm_profile_write_file(void);
void __llvm_profile_set_filename(const char *Name);
__attribute__((visibility("default"))) int p2_pgo_write(void) { return __llvm_profile_write_file(); }
__attribute__((visibility("default"))) void p2_pgo_set_filename(const char *Name) { __llvm_profile_set_filename(Name); }
C
$PS4_CC $PS4_BASE_FLAGS -O2 -fPIC -c $OUT/runtime_c.c -o $OUT/InstrProfilingRuntime.o
rm -f $OUT/libclang_rt.profile-ps4.a; llvm-ar-21 rcs $OUT/libclang_rt.profile-ps4.a $OUT/*.o
llvm-nm-21 -u $OUT/libclang_rt.profile-ps4.a | sort -u | awk '{print $2}' | sort -u | tr '\n' ' '
