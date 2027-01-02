// SpeedyNote: what the code for all networks names, but belongs to those that are left out (tools/thorough/trim_llama.py).
// Nothing here is ever called: only PaddleOCR-VL can be loaded.
#include "models/models.h"

#define LEFT_OUT { GGML_ABORT("this network is left out of SpeedyNote"); }

void llama_model_dflash::load_arch_hparams(llama_model_loader &) LEFT_OUT
void llama_model_dflash::load_arch_tensors(llama_model_loader &) LEFT_OUT
uint32_t llama_model_dflash::graph_nodes_per_tensor() const LEFT_OUT
llama_memory_i * llama_model_dflash::create_memory(const llama_memory_params &, const llama_cparams &) const LEFT_OUT
std::unique_ptr<llm_graph_context> llama_model_dflash::build_arch_graph(const llm_graph_params &) const LEFT_OUT
