# CMake cross-compilation toolchain targeting Windows x64 (`x86_64-windows-gnu`) via Zig C++
set(CMAKE_SYSTEM_NAME Windows)
set(CMAKE_SYSTEM_PROCESSOR x86_64)

if (NOT DEFINED ZIG_PYTHON_EXE)
    set(ZIG_PYTHON_EXE "python3")
endif()

# Generate wrapper scripts in the build directory if needed, or accept ZIG_CXX_WRAPPER
if (DEFINED ZIG_CXX_WRAPPER)
    set(CMAKE_CXX_COMPILER "${ZIG_CXX_WRAPPER}")
endif()
if (DEFINED ZIG_AR_WRAPPER)
    set(CMAKE_AR "${ZIG_AR_WRAPPER}")
endif()
if (DEFINED ZIG_RANLIB_WRAPPER)
    set(CMAKE_RANLIB "${ZIG_RANLIB_WRAPPER}")
endif()

set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)
