Rode na pasta `firmware/test`:
- `gcc -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined -Istubs -I../main -I../components/bento_core -I../../tools/simulador/compat test_mqtt_link.c -o test_mqtt_link && ./test_mqtt_link`
- `gcc -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined -Istubs -I../main -I../components/bento_core -I../../tools/simulador/compat test_produto_ganchos.c -o test_produto_ganchos && ./test_produto_ganchos`
- `gcc -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined -Istubs -I../main -I../components/bento_core -I../../tools/simulador/compat test_net.c -o test_net && ./test_net`
- `gcc -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined -Istubs -I../main -I../components/bento_core -I../components/bento_core/fonts -I../../tools/simulador/compat test_wifi_ui.c -o test_wifi_ui && ./test_wifi_ui`
