cmake_minimum_required(VERSION 3.16)

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
# F0.2: o produto gravado na imagem (nome em esp_app_desc). Sem -DPRODUTO o nome continua amoled_base.
# Uso: idf.py -B build/programacao -DPRODUTO=programacao build
if(DEFINED PRODUTO)
    project(bento_${PRODUTO})
else()
    project(amoled_base)
endif()
