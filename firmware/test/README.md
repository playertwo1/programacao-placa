Rode na pasta `firmware/test`:
- `gcc -std=c11 -Wall -Wextra -Werror -include ../../tools/simulador/compat/sdkconfig.h -I../main -I../components/bento_core -I../../tools/simulador/compat -I../managed_components/espressif__cjson/cJSON test_orbit_confirm.c ../main/orbit.c ../main/orbit_json.c ../components/bento_core/util.c ../managed_components/espressif__cjson/cJSON/cJSON.c -o test_orbit_confirm && ./test_orbit_confirm`
- `gcc -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined -Istubs -I../main -I../components/bento_core -I../../tools/simulador/compat test_mqtt_link.c -o test_mqtt_link && ./test_mqtt_link`
- `gcc -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined -Istubs -I../main -I../components/bento_core -I../../tools/simulador/compat test_produto_ganchos.c -o test_produto_ganchos && ./test_produto_ganchos`

