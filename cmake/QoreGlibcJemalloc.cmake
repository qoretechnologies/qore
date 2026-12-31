# Only the two CLI programs opt in. In particular, keep the allocator out of libqore's
# dependencies and out of the link flags that qcc gives to generated executables.
option(QORE_GLIBC_SYSTEM_JEMALLOC
    "Link qore and qcc to shared system jemalloc on glibc Linux (leave OFF for system malloc with Valgrind, ASan and TSan)"
    OFF)

function(qore_link_glibc_jemalloc target)
    if (NOT QORE_GLIBC_SYSTEM_JEMALLOC)
        return()
    endif()
    include(CheckCXXSourceCompiles)
    check_cxx_source_compiles("#include <features.h>
        #ifndef __GLIBC__
        #error glibc required
        #endif
        int main() { return 0; }" QORE_HAVE_GLIBC)
    if (NOT CMAKE_SYSTEM_NAME STREQUAL "Linux" OR NOT QORE_HAVE_GLIBC)
        message(FATAL_ERROR "QORE_GLIBC_SYSTEM_JEMALLOC requires Linux with glibc")
    endif()

    string(TOUPPER "${CMAKE_BUILD_TYPE}" config)
    foreach (flags CMAKE_C_FLAGS CMAKE_CXX_FLAGS CMAKE_EXE_LINKER_FLAGS CMAKE_SHARED_LINKER_FLAGS)
        if (ADDRESS_SANITIZER OR "${${flags}} ${${flags}_${config}}" MATCHES "-fsanitize=[^ ]*(address|thread)")
            message(FATAL_ERROR "ASan and TSan require system malloc. Set QORE_GLIBC_SYSTEM_JEMALLOC=OFF")
        endif()
    endforeach()

    # Some distributions install only the versioned shared object in the runtime package.
    set(CMAKE_FIND_LIBRARY_SUFFIXES ".so")
    find_library(QORE_SYSTEM_JEMALLOC_LIBRARY NAMES jemalloc libjemalloc.so.2)
    if (NOT EXISTS "${QORE_SYSTEM_JEMALLOC_LIBRARY}" OR
            NOT QORE_SYSTEM_JEMALLOC_LIBRARY MATCHES "[.]so([.][0-9]+)*$")
        message(FATAL_ERROR "QORE_GLIBC_SYSTEM_JEMALLOC requires shared system libjemalloc.so or libjemalloc.so.2")
    endif()
    # Keep a direct DT_NEEDED before libc even when the main object has no references to malloc.
    target_link_libraries(${target} "-Wl,--push-state,--no-as-needed" "${QORE_SYSTEM_JEMALLOC_LIBRARY}" "-Wl,--pop-state")
endfunction()
