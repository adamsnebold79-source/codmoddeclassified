cmake_minimum_required(VERSION 3.16)
if(NOT DEFINED CMAKE_TOOLCHAIN_FILE)
  if(DEFINED ENV{VITASDK})
    set(CMAKE_TOOLCHAIN_FILE "$ENV{VITASDK}/share/vita.toolchain.cmake" CACHE PATH "toolchain file")
  else()
    message(FATAL_ERROR "Define VITASDK first.")
  endif()
endif()

project(zombies_mod C)
include("${VITASDK}/share/vita.cmake" REQUIRED)

set(CMAKE_C_FLAGS "${CMAKE_C_FLAGS} -Wl,-q -Wall -O2 -std=gnu11 -nostdlib")

add_executable(zombies_mod src/zombies_mod.c)
target_link_libraries(zombies_mod
  taihen_stub
  SceLibKernel_stub
  SceCtrl_stub
)

vita_create_self(zombies_mod.suprx zombies_mod CONFIG exports.yml)
