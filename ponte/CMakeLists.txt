cmake_minimum_required(VERSION 3.16)
# a versão da app (usada na atualização pelo Wi-Fi) vem de main/comum.h
file(STRINGS "${CMAKE_CURRENT_LIST_DIR}/main/comum.h" _v REGEX "#define PONTE_VERSAO")
string(REGEX MATCH "\"([^\"]+)\"" _m "${_v}")
set(PROJECT_VER "${CMAKE_MATCH_1}")
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(guardbox-ponte)
