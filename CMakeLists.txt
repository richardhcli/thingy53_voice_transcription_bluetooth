# SPDX-License-Identifier: Apache-2.0

cmake_minimum_required(VERSION 3.20.0)

find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(external_library_example)

# 1. Create the 'app' target first
target_sources(app PRIVATE src/main.cpp)

# # 2. Add the Edge Impulse library (it will append its sources to 'app')
# add_subdirectory(edge_impulse)

# # 2. Link the library to your main application target
# target_compile_definitions(app PRIVATE 
#     EI_PORTING_ZEPHYR=1
#     EIDSP_USE_CMSIS_DSP=1   # <--- ENABLE HARDWARE ACCELERATION
# )
