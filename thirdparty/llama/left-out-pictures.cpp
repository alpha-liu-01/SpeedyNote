// SpeedyNote: what the code for all networks names, but belongs to those that are left out (tools/thorough/trim_llama.py).
// Nothing here is ever called: only PaddleOCR-VL can be loaded, and the rest is for speech and music.
#include "models/models.h"

#define LEFT_OUT { GGML_ABORT("this network is left out of SpeedyNote"); }
#define NO_SLOTS(name) std::vector<c2w_state_slot> name(const mtmd_hparams &, const mtmd_model &) LEFT_OUT

NO_SLOTS(list_c2w_state_slots)
NO_SLOTS(list_drama3_state_slots)
NO_SLOTS(list_fish_rt_a_state_slots)
NO_SLOTS(list_gemma4a_state_slots)
NO_SLOTS(list_lfm3a_gen_state_slots)
NO_SLOTS(list_lfm3a_state_slots)
NO_SLOTS(list_moshi_state_slots)
NO_SLOTS(list_pockettts_state_slots)
NO_SLOTS(list_vibevoice_asr_state_slots)
NO_SLOTS(list_voxcpm2_state_slots)
NO_SLOTS(list_zonos3_gen_state_slots)

int mtmd_graph_kokoro::prosody(const mtmd_model &, const float *, int, const float *, int, const float *, float, std::vector<float> &, std::vector<float> &) LEFT_OUT
int mtmd_graph_kokoro::har_source(const mtmd_model &, const std::vector<float> &, std::mt19937 &, std::vector<float> &) LEFT_OUT
int mtmd_graph_kokoro::n_har_of(int) LEFT_OUT
void mtmd_graph_kokoro::istft(const std::vector<float> &, std::vector<float> &) LEFT_OUT
int64_t mtmd_graph_music3_gen::latent_frames(int64_t) LEFT_OUT
bool mtmd_graph_nemotron_transcribe::encode_windows(mtmd_subcontext *, const mtmd_model &, mtmd_subctx_encode_params *) LEFT_OUT
void mtmd_graph_soprano::decode_spectrum(const mtmd_model &, const std::vector<float> &, std::vector<float> &) LEFT_OUT
std::string mtmd_graph_tiny_voca::g2p(const mtmd_tiny_voca &, const std::string &) LEFT_OUT
void mtmd_graph_tiny_voca::synth(const std::vector<float> &, const std::vector<float> &, std::mt19937 &, std::vector<float> &) LEFT_OUT
std::vector<float> mtmd_graph_voxcpm2_gen::time_embd(int, int) LEFT_OUT
