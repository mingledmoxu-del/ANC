cmake_minimum_required(VERSION 3.7)
project(RpiAnc)

set(CMAKE_CXX_STANDARD 14)

set(CMAKE_CXX_FLAGS "-Wall -Wextra")
set(CMAKE_CXX_FLAGS_DEBUG "${CMAKE_CXX_FLAGS_DEBUG} -g")
set(CMAKE_CXX_FLAGS_RELEASE "${CMAKE_CXX_FLAGS_RELEASE} -O3")
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

find_package(ALSA REQUIRED)
find_package(OpenMP)
if (OPENMP_FOUND)
    set(CMAKE_C_FLAGS "${CMAKE_C_FLAGS} ${OpenMP_C_FLAGS}")
    set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} ${OpenMP_CXX_FLAGS}")
    set(CMAKE_EXE_LINKER_FLAGS "${CMAKE_EXE_LINKER_FLAGS} ${OpenMP_EXE_LINKER_FLAGS}")
endif ()

file(GLOB SOURCES
        Headers/*.h
        Sources/*.cpp
        )

# Dependency of matplotlibcpp
find_package(Python3 COMPONENTS Development)
if(Python3_FOUND)
    set(PYTHON_INCLUDE_DIRS ${Python3_INCLUDE_DIRS})
    set(PYTHON_LIBRARIES ${Python3_LIBRARIES})
endif()

set(SOUND_INTERFACE_SOURCE_FILES Sources/capture.cpp Sources/playback.cpp)
set(SOURCE_FILES Sources/common.cpp Sources/processing.cpp Sources/delay_tests.cpp Sources/wm8960_init.cpp)
set(HEADER_FILES Headers/common.h Headers/constants.h Headers/FIRFilter.h Headers/LMSFilter.h Headers/BlockLMSFilter.h Headers/matplotlibcpp.h Headers/FxLMSFilter.h Headers/test_commons.h Headers/delay_tests.h Headers/subband_filtering_constants.h Headers/wm8960_init.h)
include_directories(Headers)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

add_executable(ffANC Mains/feedforward_anc.cpp ${SOURCE_FILES} ${SOUND_INTERFACE_SOURCE_FILES} ${HEADER_FILES})
target_include_directories(ffANC PRIVATE ${PYTHON_INCLUDE_DIRS} ${ALSA_INCLUDE_DIRS})
target_link_libraries(ffANC ${ALSA_LIBRARIES} ${PYTHON_LIBRARIES})

add_executable(subFFANC Mains/feedforward_anc_subband.cpp ${SOURCE_FILES} ${SOUND_INTERFACE_SOURCE_FILES} ${HEADER_FILES})
target_include_directories(subFFANC PRIVATE ${PYTHON_INCLUDE_DIRS} ${ALSA_INCLUDE_DIRS})
target_link_libraries(subFFANC ${ALSA_LIBRARIES} ${PYTHON_LIBRARIES})

add_executable(secPath Mains/offline_sec_path_modelling.cpp ${SOURCE_FILES} ${SOUND_INTERFACE_SOURCE_FILES} ${HEADER_FILES})
target_include_directories(secPath PRIVATE ${PYTHON_INCLUDE_DIRS} ${ALSA_INCLUDE_DIRS})
target_link_libraries(secPath ${ALSA_LIBRARIES} ${PYTHON_LIBRARIES})

add_executable(recNoise Mains/record_noise.cpp ${SOURCE_FILES} ${SOUND_INTERFACE_SOURCE_FILES} ${HEADER_FILES})
target_include_directories(recNoise PRIVATE ${PYTHON_INCLUDE_DIRS} ${ALSA_INCLUDE_DIRS})
target_link_libraries(recNoise ${ALSA_LIBRARIES} ${PYTHON_LIBRARIES})

add_executable(delayCheck Mains/delay_check.cpp ${SOURCE_FILES} ${SOUND_INTERFACE_SOURCE_FILES} ${HEADER_FILES})
target_include_directories(delayCheck PRIVATE ${PYTHON_INCLUDE_DIRS} ${ALSA_INCLUDE_DIRS})
target_link_libraries(delayCheck ${ALSA_LIBRARIES} ${PYTHON_LIBRARIES})

add_executable(recTestData Mains/record_test_data.cpp ${SOURCE_FILES} ${SOUND_INTERFACE_SOURCE_FILES} ${HEADER_FILES})
target_include_directories(recTestData PRIVATE ${PYTHON_INCLUDE_DIRS} ${ALSA_INCLUDE_DIRS})
target_link_libraries(recTestData ${ALSA_LIBRARIES} ${PYTHON_LIBRARIES})

add_executable(lmstest Mains/lmstest.cpp ${SOURCE_FILES} ${SOUND_INTERFACE_SOURCE_FILES} ${HEADER_FILES})
target_include_directories(lmstest PRIVATE ${PYTHON_INCLUDE_DIRS} ${ALSA_INCLUDE_DIRS})
target_link_libraries(lmstest ${ALSA_LIBRARIES} ${PYTHON_LIBRARIES})

add_executable(fxlmstest Mains/fxlmstest.cpp ${SOURCE_FILES} ${SOUND_INTERFACE_SOURCE_FILES} ${HEADER_FILES})
target_include_directories(fxlmstest PRIVATE ${PYTHON_INCLUDE_DIRS} ${ALSA_INCLUDE_DIRS})
target_link_libraries(fxlmstest ${ALSA_LIBRARIES} ${PYTHON_LIBRARIES})

# ===== Step 5: 前馈 + 在线次级路径建模 =====
add_executable(ffANC_secpath Mains/feedforward_anc_sec_path.cpp ${SOURCE_FILES} ${SOUND_INTERFACE_SOURCE_FILES} ${HEADER_FILES})
target_include_directories(ffANC_secpath PRIVATE ${PYTHON_INCLUDE_DIRS} ${ALSA_INCLUDE_DIRS})
target_link_libraries(ffANC_secpath ${ALSA_LIBRARIES} ${PYTHON_LIBRARIES})

# ===== Step 6: 混合 ANC (前馈+反馈) =====
add_executable(hybrid_anc Mains/hybrid_anc.cpp ${SOURCE_FILES} ${SOUND_INTERFACE_SOURCE_FILES} ${HEADER_FILES})
target_include_directories(hybrid_anc PRIVATE ${PYTHON_INCLUDE_DIRS} ${ALSA_INCLUDE_DIRS})
target_link_libraries(hybrid_anc ${ALSA_LIBRARIES} ${PYTHON_LIBRARIES})

# ===== Step 4: 单频 ANC 验证 =====
add_executable(sine_anc_test Mains/sine_anc_test.cpp ${SOURCE_FILES} ${SOUND_INTERFACE_SOURCE_FILES} ${HEADER_FILES})
target_include_directories(sine_anc_test PRIVATE ${PYTHON_INCLUDE_DIRS} ${ALSA_INCLUDE_DIRS})
target_link_libraries(sine_anc_test ${ALSA_LIBRARIES} ${PYTHON_LIBRARIES})

# ===== Step 1: WM8960 硬件测试 =====
add_executable(wm8960_test Mains/wm8960_test.cpp ${SOURCE_FILES} ${SOUND_INTERFACE_SOURCE_FILES} ${HEADER_FILES})
target_include_directories(wm8960_test PRIVATE ${ALSA_INCLUDE_DIRS})
target_link_libraries(wm8960_test ${ALSA_LIBRARIES})
