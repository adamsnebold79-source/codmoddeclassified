cmake_minimum_required(VERSION 3.16)
project(zombies_mod C)
include("$ENV{VITASDK}/share/vita.cmake" REQUIRED)

set(CMAKE_C_FLAGS "${CMAKE_C_FLAGS} -Wl,-q -Wall -O2 -std=gnu11")
set(CMAKE_SHARED_LINKER_FLAGS "${CMAKE_SHARED_LINKER_FLAGS} -Wl,-q")

add_executable(zombies_mod src/zombies_mod.c)
target_link_libraries(zombies_mod
  taihen_stub
  SceLibKernel_stub
  SceCtrl_stub
)

vita_create_self(zombies_mod.suprx zombies_mod CONFIG exports.yml)
