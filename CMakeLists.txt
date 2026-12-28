cmake_minimum_required(VERSION 3.16)
project(zombies_mod C)
include("$ENV{VITASDK}/share/vita.cmake" REQUIRED)

set(CMAKE_C_FLAGS "${CMAKE_C_FLAGS} -Wl,-q -Wall -O2 -std=gnu11")

add_executable(zombies_mod src/zombies_mod.c)
target_link_libraries(zombies_mod
  taihen_stub
  SceLibKernel_stub
  SceIofilemgr_stub
  SceCtrl_stub
  gcc
)
set_target_properties(zombies_mod PROPERTIES LINK_FLAGS "-nostdlib")

vita_create_self(zombies_mod.suprx zombies_mod CONFIG ${CMAKE_CURRENT_SOURCE_DIR}/exports.yml)
