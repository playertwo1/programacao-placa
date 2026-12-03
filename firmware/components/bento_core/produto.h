#pragma once
// Ganchos do produto (F0.1). O núcleo (bento_core) não conhece Habitat, Orbit, portal nem Wi-Fi do produto:
// quem monta o firmware (main) registra aqui o que o núcleo precisa chamar. Gancho não registrado = nada acontece.
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    void (*fechar_antes)(void);    // fecha telas do produto antes de o núcleo fechar as dele
    void (*fechar_depois)(void);   // depois do nav_reset (ex.: refaz a volta do portal)
    void (*abrir_wifi)(void);      // tela Wi-Fi do produto
    void (*parear)(void);          // pareamento com o PC
    // Linhas da tela Conexões: resumo do broker, título e detalhe do Lumen, detalhe das mensagens (MQTT).
    void (*conexoes)(char *broker, size_t nb, char *lumen_titulo, size_t nt, char *lumen_detalhe, size_t nd,
                     char *mensagens, size_t nm);
    // Tela Saúde (programação): se preenchido, substitui o conteúdo de Conexões.
    void (*saude)(char *sub, size_t ns, char t[3][48], char d[3][96], uint32_t cor_t[3]);
    // Tema da Casa Viva (programação): novo_tema < 0 apenas consulta 0..3; >= 0 salva e aplica.
    int (*tema_casa)(int novo_tema);
    // Seletor visual de Habitat e Habitantes (programação).
    void (*abrir_galeria_casa)(void);
    void (*cidade)(char *saida, size_t n);
    bool (*contar_trabalhando)(unsigned contagem[3]);
    bool (*alarme_tocando)(void);  // F4.2: true enquanto um alarme ou lembrete está tocando
} produto_ganchos_t;

void produto_registrar(const produto_ganchos_t *g);
const produto_ganchos_t *produto(void);  // nunca NULL

// Definida no main (produto_ganchos.c): registra o que o núcleo precisa do resto do firmware.
void produto_ganchos_registrar(void);

#ifdef __cplusplus
}
#endif
