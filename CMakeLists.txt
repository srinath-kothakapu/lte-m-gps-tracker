cmake_minimum_required(VERSION 3.16)
project(lte_m_gps_tracker C)

set(CMAKE_C_STANDARD 99)
set(CMAKE_C_STANDARD_REQUIRED ON)
add_compile_options(-Wall -Wextra -Werror -Wshadow -Wconversion -Wno-sign-conversion)

option(SANITIZE "build with address and undefined behaviour sanitizers" OFF)
if(SANITIZE)
  add_compile_options(-fsanitize=address,undefined -fno-omit-frame-pointer)
  add_link_options(-fsanitize=address,undefined)
endif()

set(LIB lib/at.c lib/nmea.c lib/report.c lib/modem.c lib/tracker.c)

add_executable(tests tests/tests.c tests/fake_hal.c ${LIB})
target_include_directories(tests PRIVATE lib tests)

add_executable(tracker_posix ports/posix/main.c ports/posix/hal_posix.c ${LIB})
target_include_directories(tracker_posix PRIVATE lib)

add_executable(nmea_dump tools/nmea_dump.c lib/nmea.c)
target_include_directories(nmea_dump PRIVATE lib)
