#include "produto.h"

static const produto_ganchos_t s_vazio;
static const produto_ganchos_t *s_g = &s_vazio;

void produto_registrar(const produto_ganchos_t *g) { s_g = g ? g : &s_vazio; }
const produto_ganchos_t *produto(void) { return s_g; }
