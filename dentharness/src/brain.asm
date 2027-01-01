; brain.asm - the external LLM: a local server or an API reasons over the harness, which stays the source of truth.
; Wire format by URL: ".../chat/completions" = OpenAI chat completions (OpenAI, Ollama, llama.cpp server, LM Studio,
; vLLM); anything else = the Anthropic Messages API (api.anthropic.com, and servers exposing /v1/messages).
; Non-streaming, one request per turn. The transport is loaded at run time like the CUDA driver, so the static
; imports stay as audited: WinHTTP (winhttp.dll, TLS by the OS) on Windows, libcurl.so.4 on Linux.
; The model gets the harness state (chat_answer's summary) in its system prompt and five deterministic tools:
; dental_lookup, analyze_image, anesthetic_max_dose, endocarditis_prophylaxis, drug_interactions.
; Settings: built-in default < settings file (dentasm.llm beside the weights, or $DENT_LLM_CONFIG; written by the
; TUI's /model, never holds a key) < DENT_LLM_URL / DENT_LLM_MODEL < /model in the TUI. Key: /key (this session
; only), else ANTHROPIC_API_KEY (Messages) / OPENAI_API_KEY (chat completions); local servers need none.

%define REQ_MAX     1048576
%define RESP_MAX    1048576
%define TXT_MAX     262144
%define ENV_MAX     2048
%define ARGS_MAX    16384
%define MODELS_MAX  6144
%define MODELS_N    56                  ; + "off" and the presets stay under MENU_MAX
%define MAX_TURNS   12
%define SSLOTS      16                  ; stream slots (Anthropic block index / OpenAI tool-call index; 15 = text)
%define SDATA       98304               ; bytes per slot
%define SSIG        8192                ; signature bytes per slot
%define DQ_BYTES    32768               ; normalised drug text (question + answer)
%define LIVE_FRAME  50000               ; us between live frames while streaming

%macro LA 7                             ; 128-byte row (US FDA labeling): agent and cartridge, mg/kg, absolute max
  %%n: db %1                            ; mg (1e9 = none), kg from which the absolute max applies (0 = min rule),
  times 96 - ($ - %%n) db 0             ; mg and epinephrine mg per cartridge (0 = plain), labeled epinephrine
  dd %2, %3, %4, %5, %6, %7, 0, 0       ; mg/kg limit (0 = none)
%endmacro
%macro AB 5                             ; 112-byte row: text before the dose, mg/kg, adult mg, kg from which the
  %%t: db %1                            ; adult dose applies (0: whichever is lower), text after
  times 84 - ($ - %%t) db 0
  dd %2, %3, %4
  %%r: db %5
  times 16 - ($ - %%r) db 0
%endmacro
%macro PRESET 3                         ; 112-byte row: name, URL, model ("*" = the first the server lists)
  %%n: db %1
  times 16 - ($ - %%n) db 0
  %%u: db %2
  times 64 - ($ - %%u) db 0
  %%m: db %3
  times 32 - ($ - %%m) db 0
%endmacro
%macro DI 3                             ; interaction row: " drug drug ... ", " drug ... ", what to do
  db %1, 0, %2, 0, %3, 0
%endmacro

SEC_RODATA
s_env_url:      db "DENT_LLM_URL", 0
s_env_model:    db "DENT_LLM_MODEL", 0
s_env_cfg:      db "DENT_LLM_CONFIG", 0
s_env_akey:     db "ANTHROPIC_API_KEY", 0
s_env_okey:     db "OPENAI_API_KEY", 0
s_cfg_name:     db "dentasm.llm", 0
s_def_url:      db "https://api.anthropic.com/v1/messages", 0
s_def_model:    db "claude-opus-5-5", 0
s_cc:           db "/chat/completions", 0
s_msgs:         db "/messages", 0
s_models:       db "/models", 0
s_http:         db "http://", 0
s_https:        db "https://", 0
s_off:          db "off", 0
s_c_on:         db "llm=on", 0
s_c_off:        db "llm=off", 0
s_c_url:        db "url=", 0
s_c_model:      db "model=", 0
s_hdr_ct:       db "content-type: application/json", 13, 10, 0
s_hdr_a:        db "anthropic-version: 2026-10-21", 13, 10
                db "anthropic-beta: server-side-fallback-2026-07-01", 13, 10, 0
s_hdr_xkey:     db "x-api-key: ", 0
s_hdr_bearer:   db "authorization: Bearer ", 0
s_crlf:         db 13, 10, 0
%ifdef WIN64
s_net_lib:      db "winhttp.dll", 0
s_net_fns:      db "WinHttpOpen", 0, "WinHttpSetTimeouts", 0, "WinHttpConnect", 0, "WinHttpOpenRequest", 0
                db "WinHttpSendRequest", 0, "WinHttpReceiveResponse", 0, "WinHttpReadData", 0, "WinHttpCloseHandle", 0, 0
w_agent:        db 'd', 0, 'e', 0, 'n', 0, 't', 0, 'a', 0, 's', 0, 'm', 0, 0, 0
w_post:         db 'P', 0, 'O', 0, 'S', 0, 'T', 0, 0, 0
w_get:          db 'G', 0, 'E', 0, 'T', 0, 0, 0
s_e_net:        db "LLM transport unavailable (winhttp.dll)", 0
%else
s_net_lib:      db "libcurl.so.4", 0
s_net_fns:      db "curl_easy_init", 0, "curl_easy_setopt", 0, "curl_easy_perform", 0, "curl_easy_cleanup", 0
                db "curl_slist_append", 0, "curl_slist_free_all", 0, 0
s_e_net:        db "LLM transport unavailable (libcurl.so.4 not installed)", 0
%endif
s_e_nomodel:    db "No LLM model chosen: /model + tab lists the server's models (or set DENT_LLM_MODEL)", 0
s_e_url:        db "LLM unreachable: ", 0
s_e_resp:       db "LLM error: ", 0
s_e_big:        db "LLM conversation too long", 0
s_e_turns:      db "LLM did not finish within the tool-call limit", 0
s_e_tool:       db "unknown tool", 0
s_e_path:       db "path missing", 0
s_e_img:        db "Could not analyse ", 0
s_e_img2:       db " (unreadable, wrong size, or the GPU engine is offline).", 0
s_stop:         db "[stop_reason ", 0
s_cut:          db "[the server's stream ended before the model finished: no answer is complete, ask again]", 0
s_tag1:         db "[LLM answer: ", 0
s_tag2:         db ", ", 0
s_tag3:         db " harness tool calls]", 0
s_busy_llm:     db "Asking the LLM", 0
s_busy_models:  db "Contacting the LLM server", 0
s_busy_think:   db "Thinking", 0
s_busy_write:   db "Writing", 0
s_loc1:         db "://127.", 0
s_loc2:         db "://localhost", 0
s_loc3:         db "://[::1]", 0
s_v1:           db "/v1/", 0
s_lms_models:   db "/api/v0/models", 0
s_embed:        db "embed", 0
s_embeddings:   db "embeddings", 0
k_state:        db '"state"', 0
k_lctx:         db '"loaded_context_length"', 0
k_mctx:         db '"max_context_length"', 0
v_loaded:       db '"loaded"', 0
s_tool_use_q:   db '"tool_use"', 0
s_m_i1:         db " (", 0
s_m_loaded:     db "loaded", 0
s_m_notld:      db "not loaded", 0
s_m_tool:       db ", tool use", 0
s_m_notool:     db ", no tool use", 0
s_m_ctx:        db ", context ", 0
s_m_i2:         db ")", 0
s_m_sw1:        db "Model switched: ", 0
s_m_sw2:        db " has no tool use in LM Studio's listing, so dentasm's tools would go unused; now ", 0
s_m_sw3:        db ". /model picks another.", 0
k_delta:        db '"delta"', 0
k_index:        db '"index"', 0
k_reasoning:    db '"reasoning_content"', 0
k_cblock:       db '"content_block"', 0
k_partial:      db '"partial_json"', 0
k_thinking:     db '"thinking"', 0
k_signature:    db '"signature"', 0
v_cbs:          db '"content_block_start"', 0
v_cbd:          db '"content_block_delta"', 0
v_md:           db '"message_delta"', 0
v_thinking:     db '"thinking"', 0
v_text_delta:   db '"text_delta"', 0
v_input_delta:  db '"input_json_delta"', 0
v_think_delta:  db '"thinking_delta"', 0
v_sig_delta:    db '"signature_delta"', 0
j_so1:          db '{"choices":[{"message":{"role":"assistant","content":', 0
j_so2:          db '},"finish_reason":"', 0
j_so3:          db '"}]}', 0
j_stc1:         db '{"id":"', 0
j_stc2:         db '","type":"function","function":{"name":"', 0
j_stc3:         db '","arguments":"', 0
j_stc4:         db '"}}', 0
j_sa1:          db '{"content":[', 0
j_sa2:          db '],"stop_reason":"', 0
j_sbt:          db '{"type":"text","text":"', 0
j_sbu1:         db '{"type":"tool_use","id":"', 0
j_sbu2:         db '","name":"', 0
j_sbu3:         db '","input":', 0
j_sbk1:         db '{"type":"thinking","thinking":"', 0
j_sbk2:         db '","signature":"', 0
s_call:         db "call_", 0
s_chk_q:        db "Harness check of the question - interaction table rows for drugs it names:", 0
s_chk_di:       db "Harness check - interactions among the drugs named in the question and this answer:", 0
s_chk_codes:    db "Harness check - ICD-10-CM codes outside dentasm's dictionary (not verified by the harness): ", 0
s_chk_teeth:    db "Harness check - tooth numbers that are not FDI (ISO 3950); Universal numbering? verify: ", 0
s_w_tooth:      db "tooth", 0
s_w_fdi:        db "fdi", 0
s_w_and:        db "and", 0
s_w_or:         db "or", 0
s_chk_given:    db "Harness check - tooth numbers that neither the question nor a harness result gave (verify; the "
                db "model may have chosen them): ", 0
s_ctx_teeth:    db "Teeth the question names, as FDI (ISO 3950) from the harness dictionary (a bare number may also be "
                db "a dose or a measurement):", 0
s_rf_hdr:       db "Harness red-flag check - the question mentions: ", 0
s_rf_act:       db "SDCEP swelling pathway: emergency medical care (emergency department) when a swelling is rapidly "
                db "increasing or likely to obstruct the airway or close the eye, or the patient is systemically unwell "
                db "(rigors, rising temperature, dehydration, lethargy); /decide urgent (clinical_decision urgent) "
                db "triages the rest.", 0
rf_words:       db " short of breath ", 0
                db " shortness of breath ", 0, " breathless ", 0
                db " stridor ", 0, " dysphagia ", 0
                db " drooling ", 0, " floor of mouth ", 0, " floor of the mouth ", 0, " raised floor ", 0
                db " ludwig ", 0, " trismus ", 0, " cannot open ", 0, " can t open ", 0, " eye closing ", 0
                db " closing the eye ", 0, " eye swollen ", 0, " swollen shut ", 0, " periorbital ", 0, " fever ", 0
                db " febrile ", 0, " rigors ", 0, " sepsis ", 0, " septic ", 0, " lethargic ", 0, " dehydrated ", 0
                db " angioedema ", 0, " chest pain ", 0, " overdose ", 0, " neck swelling ", 0, " swollen neck ", 0
                db " spreading ", 0, " cellulitis ", 0, " swallowing ", 0, " swallow ", 0, " breathing ", 0
                db " breathe ", 0, " airway ", 0, 0
s_w_teeth:      db "teeth", 0
k_stop_a:       db '"stop_reason"', 0
v_stop_a:       db '"end_turn"', 0
k_stop_o:       db '"finish_reason"', 0
v_stop_o:       db '"stop"', 0

s_sys:
    db "You are the clinical reasoning layer of dentasm, a dental radiograph harness, answering a dentist. "
    db "The harness is deterministic and outranks your recall: take every FDI tooth, ICD-10-CM code, finding, "
    db "probability and dose from the harness state below or a tool result, never invent one. Call dental_lookup "
    db "before naming a tooth, code or image finding it covers; analyze_image when the dentist names a radiograph "
    db "file; anesthetic_max_dose before stating any local anesthetic dose; drug_interactions before prescribing or "
    db "choosing an anesthetic for a medicated patient; endocarditis_prophylaxis before recommending or dosing "
    db "antibiotic prophylaxis; clinical_decision for a pulpal and apical diagnosis, periodontitis stage and "
    db "grade, or caries risk from the findings you have, then ask the dentist for the inputs it lists as unanswered. "
    db "Passages from DentBank, a preloaded reference bank of AI-drafted summaries that no clinician has reviewed, may "
    db "follow the harness state: use them as background, name the article they come from, and never let them "
    db "outrank the harness tools; dentbank_search finds more. Teeth are FDI (ISO 3950); add Universal numbers only "
    db "next to them. Name a tooth only as the dentist named it or as a harness result gives it: never choose, convert "
    db "or guess a tooth number, ask instead. For any facial or oral swelling or a red flag, call clinical_decision "
    db "urgent first and put emergency referral before anything else when it applies; mronj for exposed bone in a "
    db "patient on antiresorptives; implant for peri-implant findings. Image findings "
    db "come from a research model and need clinical and radiographic confirmation: say so when you use them. Keep "
    db "harness facts apart from your own clinical judgment, state uncertainty, and advise examination or referral "
    db "when the data cannot settle the question. Answer concisely in plain text without markdown.", 10, 10
    db "Harness state:", 10, 0

; tool definitions: name, description, JSON schema (JSON string contents: no quotes or backslashes in the text)
tool_defs:
    db "dental_lookup", 0
    db "The deterministic dentasm database: FDI tooth names (ISO 3950), the 32 ICD-10-CM codes and official titles "
    db "of its pathology dictionary, and the analysed radiograph findings per ROI with probabilities. Query in words "
    db "or codes, e.g. 36, lower left first molar, caries, K04.5, summary, codes. Words it does not know are "
    db "reported as ignored, never guessed.", 0
    db '{"type":"object","properties":{"query":{"type":"string"}},"required":["query"]}', 0
    db "analyze_image", 0
    db "Run the DentNet pipeline on a radiograph file (DICOM or 16-bit raw): modality gate, regions of interest, "
    db "FDI tooth and ICD-10-CM finding probabilities per region. It replaces the current image; dental_lookup "
    db "then answers about it.", 0
    db '{"type":"object","properties":{"path":{"type":"string","description":"the radiograph file path"}},'
    db '"required":["path"]}', 0
    db "anesthetic_max_dose", 0
    db "Maximum recommended doses of the dental local anesthetics for a body weight, in mg and 1.8 mL cartridges, "
    db "from the US FDA labeling of each dental cartridge, with epinephrine limits.", 0
    db '{"type":"object","properties":{"weight_kg":{"type":"number","description":"body weight in kg"},'
    db '"cardiac":{"type":"boolean","description":"clinically significant cardiovascular disease: epinephrine '
    db 'capped at 0.04 mg, not 0.2 mg"}},"required":["weight_kg","cardiac"]}', 0
    db "endocarditis_prophylaxis", 0
    db "Infective endocarditis antibiotic prophylaxis before dental procedures (AHA 2021 scientific statement): "
    db "which cardiac conditions and procedures need it, and the single-dose regimens for a body weight.", 0
    db '{"type":"object","properties":{"weight_kg":{"type":"number","description":"body weight in kg (adult '
    db 'doses from 40 kg)"}},"required":["weight_kg"]}', 0
    db "drug_interactions", 0
    db "Major drug interactions relevant to dentistry (vasoconstrictors, NSAIDs, antibiotics, azoles, opioids, "
    db "sedatives, anticoagulants) among the listed drugs. Not exhaustive.", 0
    db '{"type":"object","properties":{"drugs":{"type":"string","description":"every medication the patient '
    db 'takes and every drug you plan to give, generic names"}},"required":["drugs"]}', 0
    db "dentbank_search", 0
    db "Search DentBank, the preloaded dental reference bank (AI-drafted, source-linked educational summaries; none "
    db "clinician-signed-off): the best-matching passages with article title, section, path and review status. Use it "
    db "for background on any dental topic and confirm against the article's cited sources.", 0
    db '{"type":"object","properties":{"query":{"type":"string","description":"keywords"}},"required":["query"]}', 0
    db 0

j_model:        db '{"model":"', 0
j_head_a:       db ',"max_tokens":16000,"stream":true,"output_config":{"effort":"high"},"fallbacks":"default",'
                db '"tools":[', 0
j_head_o:       db ',"stream":true,"tools":[', 0
j_temp:         db ',"temperature":0', 0       ; local servers only: the Anthropic API rejects sampling parameters
j_quote:        db '"', 0
j_lbr:          db '[', 0
j_rbr:          db ']', 0
j_braces:       db '{}', 0
j_tool_a1:      db '{"name":"', 0
j_tool_a2:      db '","description":"', 0
j_tool_a3:      db '","input_schema":', 0
j_tool_o1:      db '{"type":"function","function":{"name":"', 0
j_tool_o3:      db '","parameters":', 0
j_sys_a:        db '],"system":"', 0
j_sys_o:        db '],"messages":[{"role":"system","content":"', 0
j_user_a:       db '","messages":[{"role":"user","content":"', 0
j_user_o:       db '"},{"role":"user","content":"', 0
j_qend:         db '"}', 0
j_asst:         db ',{"role":"assistant","content":', 0
j_tcalls:       db ',"tool_calls":', 0
j_null:         db 'null', 0
j_res:          db ',{"role":"user","content":[', 0
j_tr1:          db '{"type":"tool_result","tool_use_id":"', 0
j_to1:          db ',{"role":"tool","tool_call_id":"', 0
j_tr2:          db '","content":"', 0
j_close:        db ']}', 0
j_comma:        db ',', 0
k_content:      db '"content"', 0
k_type:         db '"type"', 0
k_text:         db '"text"', 0
k_id:           db '"id"', 0
k_name:         db '"name"', 0
k_input:        db '"input"', 0
k_choices:      db '"choices"', 0
k_message:      db '"message"', 0
k_tool_calls:   db '"tool_calls"', 0
k_function:     db '"function"', 0
k_arguments:    db '"arguments"', 0
k_data:         db '"data"', 0
k_query:        db '"query"', 0
k_path:         db '"path"', 0
k_drugs:        db '"drugs"', 0
k_weight:       db '"weight_kg"', 0
k_cardiac:      db '"cardiac"', 0
v_text:         db '"text"', 0
v_tool_use:     db '"tool_use"', 0
n_lookup:       db "dental_lookup", 0
n_image:        db "analyze_image", 0
n_dose:         db "anesthetic_max_dose", 0
n_abx:          db "endocarditis_prophylaxis", 0
n_di:           db "drug_interactions", 0
n_dec:          db "clinical_decision", 0
n_bank:         db "dentbank_search", 0
k_framework:    db '"framework"', 0
k_answers:      db '"answers"', 0
j_dec_desc:     db "Deterministic clinical decision tables with typed answers: one certain result (route auto), or, "
                db "when inputs are missing, abstain with the set of results still possible (route review) and the "
                db "unanswered keys. framework pulp = AAE pulpal + apical diagnosis; perio = 2017 AAP/EFP periodontitis "
                db "stage, grade and extent; caries = ADA caries risk assessment (age >6); caries06 = the same for age "
                db "0-6; urgent = SDCEP swelling triage (emergency medical, urgent dental or routine care: use it for "
                db "any facial or oral swelling); mronj = AAOMS 2022 MRONJ definition and stage; implant = 2017 "
                db "peri-implant health, mucositis or peri-implantitis. answers = blank-separated key=keyword pairs; "
                db "leave out what is unknown. ", 0
j_dec_schema:   db '","input_schema":{"type":"object","properties":{"framework":{"type":"string","enum":["pulp",'
                db '"perio","caries","caries06","urgent","mronj","implant"]},"answers":{"type":"string"}},'
                db '"required":["framework","answers"]}}', 0
j_dec_schemo:   db '","parameters":{"type":"object","properties":{"framework":{"type":"string","enum":["pulp",'
                db '"perio","caries","caries06","urgent","mronj","implant"]},"answers":{"type":"string"}},'
                db '"required":["framework","answers"]}}}', 0
hex_digits:     db "0123456789abcdef"

; ---- /model, /key
s_m_on:         db "LLM on", 0
s_m_off_t:      db "LLM off", 0
s_m_nomodel:    db "(no model: /model + tab lists the server's)", 0
s_m_fa:         db "Anthropic Messages", 0
s_m_fo:         db "OpenAI chat completions", 0
s_m_key:        db " · key ", 0
s_m_k0:         db "none", 0
s_m_k1:         db "from /key (this session)", 0
s_m_k2a:        db "from ANTHROPIC_API_KEY", 0
s_m_k2o:        db "from OPENAI_API_KEY", 0
s_m_n1:         db "server lists ", 0
s_m_n2:         db " models: /model + tab picks one", 0
s_m_unreach:    db "server unreachable", 0
s_m_nolist:     db "no model list from the server: ", 0
s_m_go:         db "Typed questions go to the LLM, which answers through the harness tools; /model off for "
                db "dictionary answers; /key sets an API key.", 0
s_m_stop:       db "Typed questions are answered from the dictionary; /model <name> connects an LLM.", 0
s_m_saved:      db "settings: ", 0
s_m_hint:       db "/model connects an LLM to the chat: ollama, llama.cpp, lmstudio, vllm (local) or claude, openai "
                db "(API); tab lists them.", 0
s_m_start:      db "  (/model to change, /model off for dictionary answers)", 0
s_k_set:        db "API key set for this session (not saved)", 0
s_k_clr:        db "API key cleared: ANTHROPIC_API_KEY / OPENAI_API_KEY apply if set", 0
s_key_echo:     db "/key ••••••••", 0
align 16
presets:
    PRESET "claude",    "https://api.anthropic.com/v1/messages",        "claude-opus-5-5"
    PRESET "openai",    "https://api.openai.com/v1/chat/completions",   ""
    PRESET "ollama",    "http://127.0.0.1:11434/v1/chat/completions",   "*"
    PRESET "llama.cpp", "http://127.0.0.1:8080/v1/chat/completions",    "*"
    PRESET "lmstudio",  "http://127.0.0.1:1234/v1/chat/completions",    "*"
    PRESET "vllm",      "http://127.0.0.1:8000/v1/chat/completions",    "*"
presets_end:

; ---- anesthetic_max_dose
s_la_hdr1:      db "Maximum recommended doses for ", 0
s_la_hdr2:      db " kg, from the US FDA labeling of each dental cartridge (DailyMed); cartridge counts rounded "
                db "down. Epinephrine per appointment: ", 0
s_la_hdr3:      db " mg, a textbook convention (Malamed: 0.2 mg healthy, 0.04 mg with cardiovascular disease), "
                db "not FDA labeling, which says to use vasoconstrictor solutions with extreme caution in "
                db "cardiovascular disease. Doses do not add across agents: combined, stay under the lower maximum.", 10, 0
s_la_max:       db ": max ", 0
s_la_mg:        db " mg = ", 0
s_la_carts:     db " cartridges", 0
s_la_lbl:       db "; labeled epinephrine limit ", 0
s_la_epi:       db "; epinephrine convention ", 0
s_la_lim:       db " -> limit ", 0
s_la_foot:      db "Labeling: articaine is labeled for ages 4 and up; bupivacaine is not recommended under 12 years; "
                db "for children, lidocaine, mepivacaine and prilocaine labels also give Clark's rule. Reduce doses "
                db "for debilitated, elderly or acutely ill patients.", 10, 0
s_la_bad:       db "weight_kg must be a number from 1 to 300", 0
align 4
la_rows:
    LA "articaine 4% epinephrine 1:100,000 (1.7 mL cartridge = 68 mg)",        7.0, 1.0e9, 0.0, 68.0, 0.017, 0.0017
    LA "lidocaine 2% epinephrine 1:100,000 (1.7 mL cartridge = 34 mg)",        7.0, 500.0, 0.0, 34.0, 0.017, 0.0
    LA "mepivacaine 3% plain (1.7 mL cartridge = 51 mg)",                      6.6, 400.0, 0.0, 51.0, 0.0, 0.0
    LA "prilocaine 4% plain (1.8 mL cartridge = 72 mg)",                       8.0, 600.0, 70.0, 72.0, 0.0, 0.0
    LA "bupivacaine 0.5% epinephrine 1:200,000 (1.8 mL cartridge = 9 mg)",     1.0e9, 90.0, 0.0, 9.0, 0.009, 0.0
la_end:
f_epi_ok:       dd 0.2
f_epi_cv:       dd 0.04
f_300:          dd 300.0
f_eps:          dd 0.001

; ---- endocarditis_prophylaxis
s_ab_hdr:
    db "Infective endocarditis prophylaxis: AHA 2021 scientific statement (Wilson et al., Circulation "
    db "2021;143:e963-e978, doi 10.1161/CIR.0000000000000969), as reproduced by the ADA and NCBI StatPearls.", 10
    db "Reasonable only for: prosthetic cardiac valves, including transcatheter-implanted prostheses and "
    db "homografts; prosthetic material used for valve repair, such as annuloplasty rings and chords; left "
    db "ventricular assist devices or implantable heart; previous infective endocarditis; unrepaired cyanotic "
    db "congenital heart disease, including palliative shunts and conduits; a congenital heart defect completely "
    db "repaired with prosthetic material or a device, during the first 6 months after the procedure; repaired "
    db "congenital heart disease with residual shunts or valvular regurgitation at or adjacent to a prosthetic patch "
    db "or device; pulmonary artery valve or conduit placement (e.g. Melody valve, Contegra conduit); cardiac "
    db "transplant recipients with valve regurgitation from a structurally abnormal valve.", 10
    db "Not recommended for other cardiac conditions, e.g. pacemakers or implantable cardioverter-defibrillators, "
    db "successfully repaired septal defects, peripheral vascular grafts or stents, ventriculoatrial shunts, vena "
    db "cava filters, pledgets.", 10
    db "Procedures: all dental procedures that manipulate gingival tissue or the periapical region of teeth or "
    db "perforate the oral mucosa (including intraligamentary injections, scaling and root planing, extractions, "
    db "implant placement, endodontic instrumentation beyond the apex). Not: anesthetic injections through "
    db "noninfected tissue, radiographs, placing or adjusting removable prosthodontic or orthodontic appliances or "
    db "brackets, restorative work confined to the crown, suture removal, shedding of primary teeth, bleeding from "
    db "trauma to the lips or oral mucosa.", 10
    db "Prosthetic joint implants: in general not recommended (ADA 2015 clinical practice guideline: Sollecito et "
    db "al., JADA 2015;146(1):11-16.e8).", 10
    db "Single dose 30-60 min before the procedure (if missed, it may be given up to 2 hours after). A patient "
    db "already taking an antibiotic gets one of another class. Doses for ", 0
s_ab_kg:        db " kg (children: mg/kg, never above the adult dose; doxycycline 2.2 mg/kg under 45 kg, "
                db "100 mg from 45 kg):", 10, 0
s_ab_foot:      db "* no cephalosporin after anaphylaxis, angioedema or urticaria with penicillins or ampicillin. "
                db "Clindamycin is no longer recommended.", 10, 0
align 4
ab_rows:
    AB "oral: amoxicillin ",                                               50.0, 2000.0, 0.0,  " mg PO"
    AB "cannot take oral: ampicillin ",                                    50.0, 2000.0, 0.0,  " mg IM/IV"
    AB "  or cefazolin or ceftriaxone ",                                   50.0, 1000.0, 0.0,  " mg IM/IV"
    AB "penicillin allergy, oral: cephalexin* ",                           50.0, 2000.0, 0.0,  " mg PO"
    AB "  or azithromycin or clarithromycin ",                             15.0, 500.0,  0.0,  " mg PO"
    AB "  or doxycycline ",                                                2.2,  100.0,  45.0, " mg PO"
    AB "penicillin allergy, cannot take oral: cefazolin or ceftriaxone* ", 50.0, 1000.0, 0.0,  " mg IM/IV"
ab_end:

; ---- drug_interactions
s_di_hdr:       db "Major dental drug interactions, each row from US FDA labeling (DailyMed) unless marked otherwise. "
                db "Not exhaustive: a pair missing here is not proof of safety.", 10, 0
s_di_one:       db "No interaction in this table between the listed drugs. Rows involving one of them:", 10, 0
s_di_none:      db "None of the listed drugs is in this table.", 10, 0
s_di_bul:       db "- ", 0
%define DI_VASO " epinephrine adrenaline levonordefrin articaine septocaine vasoconstrictor "
%define DI_NSAID " ibuprofen naproxen ketorolac diclofenac aspirin celecoxib meloxicam etodolac nabumetone nsaid nsaids "
%define DI_LA " articaine benzocaine bupivacaine lidocaine mepivacaine prilocaine procaine tetracaine "
%define DI_3A4 " clarithromycin erythromycin ketoconazole itraconazole posaconazole voriconazole ritonavir "
di_tab:
    DI DI_VASO, " propranolol nadolol pindolol timolol sotalol ", \
       "Vasoconstrictor + nonselective beta-blocker: severe hypertension and bradycardia. Concurrent use should generally be avoided; if necessary, monitor blood pressure and heart rate carefully."
    DI DI_VASO, " amitriptyline nortriptyline imipramine desipramine doxepin clomipramine protriptyline trimipramine phenelzine tranylcypromine isocarboxazid selegiline rasagiline maoi maois ", \
       "Vasoconstrictor + MAO inhibitor or tricyclic antidepressant: severe, prolonged hypertension. Concurrent use should generally be avoided; if necessary, monitor the patient carefully."
    DI DI_VASO, " methylergonovine ergonovine methylergometrine ", \
       "Vasoconstrictor + ergot-type oxytocic: severe, persistent hypertension or cerebrovascular accident. Do not combine."
    DI DI_VASO, " chlorpromazine prochlorperazine promethazine haloperidol droperidol ", \
       "Vasoconstrictor + phenothiazine or butyrophenone: the pressor effect of epinephrine may be reduced or reversed."
    DI DI_VASO, " halothane chloroform cyclopropane trichloroethylene ", \
       "Vasoconstrictor during or after these inhalation anesthetics: serious dose-related cardiac arrhythmias."
    DI DI_VASO, " cocaine methamphetamine amphetamine crack meth ", \
       "Vasoconstrictor after recent cocaine or methamphetamine use: hypertensive crisis, arrhythmia, myocardial infarction. Defer elective treatment. Not FDA labeling: textbook guidance (Malamed) is no vasoconstrictor within 24 h of cocaine use."
    DI DI_NSAID, " warfarin apixaban rivaroxaban dabigatran edoxaban heparin enoxaparin clopidogrel prasugrel ticagrelor sertraline fluoxetine paroxetine citalopram escitalopram venlafaxine duloxetine ", \
       "NSAID or aspirin + anticoagulant, antiplatelet, SSRI or SNRI: more bleeding, including serious gastrointestinal bleeding. Prefer acetaminophen; do not stop an anticoagulant without the prescriber; use local hemostasis."
    DI DI_NSAID, " lisinopril enalapril ramipril captopril benazepril losartan valsartan irbesartan olmesartan candesartan hydrochlorothiazide chlorthalidone furosemide propranolol metoprolol atenolol ", \
       "NSAID + ACE inhibitor, ARB, diuretic or beta-blocker: weaker antihypertensive and diuretic effect; in the elderly, volume-depleted or those with renal impairment, acute kidney injury. Monitor blood pressure; keep NSAID courses short."
    DI DI_NSAID, " lithium ", \
       "NSAID + lithium: raised plasma lithium and toxicity. Monitor for lithium toxicity, or avoid."
    DI DI_NSAID, " methotrexate ", \
       "NSAID + methotrexate: methotrexate toxicity. Monitor, or avoid."
    DI " amoxicillin ampicillin penicillin ", " methotrexate ", \
       "Penicillin + methotrexate: reduced renal clearance of methotrexate and toxicity. Coordinate with the prescriber."
    DI " doxycycline tetracycline minocycline ", " amoxicillin ampicillin penicillin ", \
       "Tetracycline + penicillin: the bacteriostatic tetracycline may interfere with the bactericidal penicillin. Avoid co-administration."
    DI " doxycycline tetracycline minocycline ", " antacid antacids aluminum calcium magnesium bismuth iron ", \
       "Tetracycline + antacid containing aluminum, calcium or magnesium, bismuth subsalicylate or iron: impaired tetracycline absorption. Do not take them together."
    DI " metronidazole ", " alcohol ethanol ", \
       "Metronidazole + alcohol or propylene glycol: disulfiram-like reaction (abdominal cramps, nausea, vomiting, headache, flushing). None during treatment and for at least 3 days after."
    DI " metronidazole fluconazole miconazole voriconazole ketoconazole ciprofloxacin clarithromycin erythromycin doxycycline tetracycline minocycline ", " warfarin ", \
       "Warfarin + metronidazole, azole antifungal (miconazole oral gel included), ciprofloxacin, clarithromycin, erythromycin or tetracycline: stronger anticoagulant effect, raised INR. Monitor the INR or choose another antimicrobial."
    DI DI_3A4, " simvastatin lovastatin atorvastatin ", \
       "Strong CYP3A4 inhibitor + simvastatin or lovastatin: contraindicated (myopathy, rhabdomyolysis); atorvastatin: rhabdomyolysis reported with clarithromycin. Use azithromycin, or suspend the statin during the course."
    DI DI_3A4, " triazolam midazolam alprazolam ", \
       "CYP3A4 inhibitor + triazolam, midazolam or alprazolam: higher benzodiazepine levels, deeper and longer sedation. Triazolam is contraindicated with ketoconazole and itraconazole, and not recommended with other azoles."
    DI " hydrocodone oxycodone codeine tramadol morphine tapentadol hydromorphone opioid opioids ", " alprazolam diazepam lorazepam clonazepam triazolam midazolam zolpidem gabapentin pregabalin alcohol ethanol ", \
       "Opioid + benzodiazepine, other CNS depressant or alcohol: profound sedation, respiratory depression, coma, death (boxed warning; gabapentinoids: FDA 2019 safety communication). Avoid co-prescribing; lowest dose, shortest course."
    DI " tramadol ", " sertraline fluoxetine paroxetine citalopram escitalopram venlafaxine duloxetine amitriptyline nortriptyline imipramine phenelzine tranylcypromine selegiline linezolid sumatriptan rizatriptan ", \
       "Tramadol + serotonergic drug (SSRI, SNRI, tricyclic, MAO inhibitor, triptan): serotonin syndrome; with MAO inhibitors or SSRIs also seizures. Prefer another analgesic."
    DI " codeine tramadol ", " fluoxetine paroxetine bupropion quinidine ", \
       "Codeine or tramadol + CYP2D6 inhibitor: less active metabolite (reduced analgesia or opioid withdrawal) and, for tramadol, more parent drug (seizures, serotonin syndrome). Choose another analgesic."
    DI " codeine ", DI_3A4, \
       "Codeine + CYP3A4 inhibitor (macrolide, azole, ritonavir): more codeine converted to morphine, prolonged effects and potentially fatal respiratory depression."
    DI DI_LA, " nitroglycerin nitroprusside nitrous dapsone nitrofurantoin sulfamethoxazole sulfonamide sulfasalazine chloroquine primaquine quinine phenytoin phenobarbital valproate metoclopramide cyclophosphamide flutamide hydroxyurea ifosfamide rasburicase acetaminophen ", \
       "Local anesthetic + another methemoglobin-inducing drug (nitrates and nitrous oxide, dapsone, sulfonamides, antimalarials, some anticonvulsants, acetaminophen, ...): methemoglobinemia, most in G6PD deficiency, infants under 6 months and cardiac or pulmonary compromise. Monitor for cyanosis."
    DI " acetaminophen paracetamol ", " warfarin ", \
       "Acetaminophen + warfarin (randomized trials, not labeling: Mahe 2006, Zhang 2011): 2 g a day or more raised the INR within days. Monitor the INR when it is taken regularly."
    db 0

SEC_BSS
g_brain:        resb 1                  ; questions go to the LLM (-L, or /model in the TUI)
g_cfg_on:       resb 1                  ; the settings file says llm=on
g_llm_init:     resb 1
g_net:          resb 1                  ; 0 not tried, 1 ready, 2 unavailable
g_local:        resb 1                  ; the URL is a loopback server
g_stream:       resb 1                  ; this request streams (SSE)
g_mlms:         resb 1                  ; g_mscore / g_mctx describe g_models (LM Studio listing)
g_sev:          resd 1                  ; SSE events seen
g_live_slot:    resd 1                  ; the stream slot the TUI shows live, -1 none
g_sat:          resq 1                  ; first response byte not yet split into lines
g_slast:        resq 1                  ; last live frame (us)
g_sfr:          resb 64                 ; finish_reason / stop_reason
g_skind:        resb SSLOTS             ; stream slots: 0 none, 1 text, 2 tool call, 3 thinking, 4 raw block
g_slen:         resd SSLOTS
g_ssiglen:      resd SSLOTS
g_sid:          resb SSLOTS * 96
g_sname:        resb SSLOTS * 96
g_mscore:       resb MODELS_N           ; 4 loaded, 2 tool use, 1 context >= 8192
g_mctx:         resd MODELS_N
g_mtscore:      resb MODELS_N
g_mtctx:        resd MODELS_N
g_mtype:        resb 40
g_lring:        resd 2 * 16             ; live rows: start, length
g_tallow:       resq 1                  ; FDI teeth (g_tt bits) the question or a harness result gave
g_inllm:        resb 1                  ; brain_answer runs: harness output feeds the LLM
g_txlist:       resd 1
                resb LST_MAX
g_rflist:       resd 1
                resb LST_MAX
g_cklist:       resd 1
                resb LST_MAX
g_tklist:       resd 1
                resb LST_MAX
g_fmt:          resb 1                  ; 0 Anthropic Messages, 1 OpenAI chat completions
g_secure:       resb 1
g_rovf:         resb 1                  ; request overflow
g_get:          resb 1
g_port:         resd 1
g_nt:           resd 1                  ; tool calls this turn
g_ntool:        resd 1                  ; tool calls this answer
g_nmodels:      resd 1
g_kg:           resd 1
g_nread:        resq 1
g_rlen:         resq 1
g_rn:           resq 1                  ; response bytes
g_txtlen:       resq 1
g_cap:          resq 1                  ; cap_begin's output position
g_cpfx_save:    resq 1
g_hsess:        resq 1                  ; WinHTTP session
g_hreq:         resq 1                  ; WinHTTP request
g_verb:         resq 1
g_rqurl:        resq 1
g_oend:         resq 1
g_net_fn:       resq 8
g_url:          resb ENV_MAX
g_murl:         resb ENV_MAX + 16
g_model:        resb 256
g_key:          resb 512
g_ukey:         resb 512                ; /key: this session only
g_hdr:          resb 1024
g_cfgpath:      resb EXE_PATH_MAX + 64
g_cfgbuf:       resb 2 * ENV_MAX + 64
g_whost:        resw 256
g_wpath:        resw ENV_MAX + 16
g_whdr:         resw 1024
g_tq:           resb ENV_MAX + 16
g_tpath:        resb LINE_MAX + 16
g_dq:           resb DQ_BYTES
g_models:       resb MODELS_MAX + 2
g_mtmp:         resb MODELS_MAX + 2
g_args:         resb ARGS_MAX
alignb 64
g_ssig:         resb SSLOTS * SSIG
g_sdata:        resb SSLOTS * SDATA
alignb 64
g_req:          resb REQ_MAX
g_resp:         resb RESP_MAX
g_txt:          resb TXT_MAX

section .text

; ---------------------------------------------------------------- the answer loop

; brain_answer(rdi = question, esi = length): the external model's answer lines, appended to the output buffer
brain_answer:
    push rbx
    push r12
    push r13
    push r14
    push r15
    mov r12, rdi
    mov r13d, esi
    mov byte [rel g_inllm], 1           ; harness output from here on feeds the LLM
    call llm_init
    call net_lib
    test eax, eax
    jz .lib
    lea rdi, [rel s_e_net]
    call a_text
    jmp .ret
.lib:
    cmp byte [rel g_model], 0
    jne .model
    lea rdi, [rel s_e_nomodel]
    call a_text
    jmp .ret
.model:
    call hdr_build
    xor eax, eax
    mov [rel g_rlen], rax
    mov [rel g_rovf], al
    mov [rel g_ntool], eax
    lea rdi, [rel j_model]
    call req_str
    lea rdi, [rel g_model]
    call req_esc_str
    lea rdi, [rel j_quote]
    call req_str
    cmp byte [rel g_local], 0           ; deterministic sampling where the server allows it
    je .notemp
    lea rdi, [rel j_temp]
    call req_str
.notemp:
    lea rdi, [rel j_head_a]
    lea rax, [rel j_head_o]
    cmp byte [rel g_fmt], 0
    cmovne rdi, rax
    call req_str
    call emit_tools
    lea rdi, [rel j_sys_a]
    lea rax, [rel j_sys_o]
    cmp byte [rel g_fmt], 0
    cmovne rdi, rax
    call req_str
    lea rdi, [rel s_sys]
    call req_esc_str
    call cap_begin                      ; harness state = the chat summary
    lea rdi, [rel s_q_summary]
    mov esi, 7
    call chat_answer
    call cap_end
    call cap_begin                      ; then DentBank's best passages for the question
    mov rdi, r12
    mov esi, r13d
    mov edx, 3
    mov ecx, 700
    call bank_context
    call cap_end
    call cap_begin                      ; and the interaction table's pairs among the question's drugs
    mov rdi, r12
    mov esi, r13d
    xor edx, edx
    call di_norm
    lea rdi, [rel s_chk_q]
    call di_pairs
    call cap_end
    mov rdi, r12                        ; the teeth the question names: the only ones the answer may use unasked
    mov esi, r13d
    call q_teeth
    mov [rel g_tallow], rax
    call cap_begin
    mov rax, [rel g_tallow]
    test rax, rax
    jz .noteeth
    mov [rel g_tt], rax
    lea rdi, [rel s_ctx_teeth]
    call a_text
    call a_teeth
.noteeth:
    mov rdi, r12                        ; and the question's red flags
    mov esi, r13d
    call rf_check
    call cap_end
    lea rdi, [rel j_user_a]
    lea rax, [rel j_user_o]
    cmp byte [rel g_fmt], 0
    cmovne rdi, rax
    call req_str
    mov rdi, r12
    mov esi, r13d
    call req_esc
    lea rdi, [rel j_qend]
    call req_str
    mov r14d, MAX_TURNS
.turn:
    lea rdi, [rel j_close]              ; close messages + body for this request only
    call req_str
    cmp byte [rel g_rovf], 0
    jne .too_long
    cmp byte [rel g_tui], 0
    je .post
    lea rdi, [rel s_busy_llm]
    call tui_busy
.post:
    call sse_reset
    mov byte [rel g_stream], 1
    lea rdi, [rel g_url]
    xor esi, esi
    call net_req
    mov byte [rel g_stream], 0
    mov qword [rel g_busy], 0
    mov dword [rel g_live_slot], -1
    sub qword [rel g_rlen], 2
    test rax, rax
    js .unreach
    cmp dword [rel g_sev], 0            ; streamed: rebuild the plain response the parsers read
    je .plain
    call sse_finish
.plain:
    xor eax, eax
    mov [rel g_nt], eax
    mov [rel g_txtlen], rax
    mov [rel g_txt], al
    cmp byte [rel g_fmt], 0
    jne .po
    call parse_a
    jmp .parsed
.po:
    call parse_o
.parsed:
    test eax, eax
    jnz .bad
    cmp dword [rel g_nt], 0
    je .final
    dec r14d
    jnz .turn
    lea rdi, [rel s_e_turns]
    call a_text
    jmp .ret
.final:
    lea rdi, [rel g_txt]
    call a_text
    mov rdi, r12                        ; harness checks of the answer
    mov esi, r13d
    call claim_check
    mov rdi, r12
    mov esi, r13d
    call rf_check
    lea rdx, [rel k_stop_a]
    lea r15, [rel v_stop_a]
    cmp byte [rel g_fmt], 0
    je .stopk
    lea rdx, [rel k_stop_o]
    lea r15, [rel v_stop_o]
.stopk:
    lea rdi, [rel g_resp]
    mov rsi, [rel g_rn]
    add rsi, rdi
    call js_key
    test rax, rax
    jz .tag
    cmp byte [rax], '"'
    jne .tag
    mov rbx, rax
    cmp byte [rax + 1], '"'             ; no reason at all: the stream was cut before the model finished
    jne .why
    lea rdi, [rel s_cut]
    call a_text
    jmp .tag
.why:
    mov rdi, rax
    mov rsi, r15
    call str_pfx
    test eax, eax
    jnz .tag
    call a_line                         ; refusal, max_tokens, length, ...: say why the text stops
    lea rdi, [rel s_stop]
    call out_str
    mov rdi, rbx
    call js_skip
    lea rdi, [rbx + 1]
    lea rsi, [rax - 2]
    sub rsi, rbx
    call out_mem
    mov edi, ']'
    call out_chr
    call a_end
.tag:
    call a_line
    lea rdi, [rel s_tag1]
    call out_str
    lea rdi, [rel g_model]
    call out_str
    lea rdi, [rel s_tag2]
    call out_str
    mov edi, [rel g_ntool]
    call out_u32
    lea rdi, [rel s_tag3]
    call out_str
    call a_end
    jmp .ret
.too_long:
    lea rdi, [rel s_e_big]
    call a_text
    jmp .ret
.unreach:
    call a_line
    lea rdi, [rel s_e_url]
    call out_str
    lea rdi, [rel g_url]
    call out_str
    call a_end
    jmp .ret
.bad:
    call a_line
    lea rdi, [rel s_e_resp]
    call out_str
    call out_resp
    call a_end
.ret:
    mov byte [rel g_inllm], 0
    pop r15
    pop r14
    pop r13
    pop r12
    pop rbx
    ret

; out_resp: the response's first 600 bytes on one line (an HTTP error body)
out_resp:
    push rbx
    push r12
    sub rsp, 8
    lea rbx, [rel g_resp]
    lea r12, [rbx + 600]
.ch:
    movzx edi, byte [rbx]
    test edi, edi
    jz .end
    cmp rbx, r12
    jae .end
    mov eax, ' '
    cmp edi, ' '
    cmovb edi, eax
    call out_chr
    inc rbx
    jmp .ch
.end:
    add rsp, 8
    pop r12
    pop rbx
    ret

; emit_tools: the tool definitions in the active format
emit_tools:
    push rbx
    lea rbx, [rel tool_defs]
.t:
    cmp byte [rbx], 0
    je .ret
    lea rax, [rel tool_defs]
    cmp rbx, rax
    je .first
    lea rdi, [rel j_comma]
    call req_str
.first:
    lea rdi, [rel j_tool_a1]
    lea rax, [rel j_tool_o1]
    cmp byte [rel g_fmt], 0
    cmovne rdi, rax
    call req_str
    mov rdi, rbx
    call .field
    lea rdi, [rel j_tool_a2]
    call req_str
    mov rdi, rbx
    call .field
    lea rdi, [rel j_tool_a3]
    lea rax, [rel j_tool_o3]
    cmp byte [rel g_fmt], 0
    cmovne rdi, rax
    call req_str
    mov rdi, rbx
    call .field
    lea rdi, [rel j_qend + 1]           ; "}"
    call req_str
    cmp byte [rel g_fmt], 0
    je .t
    lea rdi, [rel j_qend + 1]
    call req_str
    jmp .t
.ret:
    lea rdi, [rel j_comma]              ; clinical_decision: its keys and keywords come from decide.asm's tables
    call req_str
    lea rdi, [rel j_tool_a1]
    lea rax, [rel j_tool_o1]
    cmp byte [rel g_fmt], 0
    cmovne rdi, rax
    call req_str
    lea rdi, [rel n_dec]
    call req_str
    lea rdi, [rel j_tool_a2]
    call req_str
    lea rdi, [rel j_dec_desc]
    call req_str
    call emit_dec_keys
    lea rdi, [rel j_dec_schema]
    lea rax, [rel j_dec_schemo]
    cmp byte [rel g_fmt], 0
    cmovne rdi, rax
    call req_str
    pop rbx
    ret
.field:                                 ; rdi = rbx: emit it, rbx after its NUL
    call req_str
    lea rbx, [rdi + 1]
    ret

; parse_a -> eax = 0, or 1 (no content array): Anthropic content blocks; the assistant turn goes back verbatim
; (thinking blocks included), each tool_use gets its tool_result
parse_a:
    push rbx
    push r12
    push r13
    push r15
    sub rsp, 8
    lea rdi, [rel g_resp]
    mov rsi, [rel g_rn]
    add rsi, rdi
    lea rdx, [rel k_content]
    call js_key
    test rax, rax
    jz .bad
    cmp byte [rax], '['
    jne .bad
    mov r12, rax
    mov rdi, rax
    call js_skip
    mov rbx, rax                        ; content array end
    lea rdi, [rel j_asst]
    call req_str
    mov rdi, r12
    mov rsi, rbx
    sub rsi, r12
    call req_mem
    lea rdi, [rel j_qend + 1]
    call req_str
    lea rdi, [rel j_res]
    call req_str
    inc r12
.blk:
    cmp r12, rbx
    jae .done
    cmp byte [r12], '{'
    je .obj
    inc r12                             ; blanks and commas
    jmp .blk
.obj:
    mov rdi, r12
    call js_skip
    mov r13, rax
    mov rdi, r12
    mov rsi, r13
    lea rdx, [rel k_type]
    call js_key
    test rax, rax
    jz .next
    mov r15, rax
    mov rdi, rax
    lea rsi, [rel v_text]
    call str_pfx
    test eax, eax
    jnz .text
    mov rdi, r15
    lea rsi, [rel v_tool_use]
    call str_pfx
    test eax, eax
    jz .next
    mov rdi, r12
    mov rsi, r13
    call tool_a
    jmp .next
.text:
    mov rdi, r12
    mov rsi, r13
    lea rdx, [rel k_text]
    call js_key
    test rax, rax
    jz .next
    cmp byte [rax], '"'
    jne .next
    mov rdi, rax
    call txt_add
.next:
    mov r12, r13
    jmp .blk
.done:
    cmp dword [rel g_nt], 0
    je .ok
    lea rdi, [rel j_close]              ; close the tool_result message
    call req_str
.ok:
    xor eax, eax
    jmp .ret
.bad:
    mov eax, 1
.ret:
    add rsp, 8
    pop r15
    pop r13
    pop r12
    pop rbx
    ret

; tool_a(rdi = tool_use block, rsi = its end)
tool_a:
    push rbx
    push r12
    push r13
    push r14
    push r15
    mov rbx, rdi
    mov r12, rsi
    cmp dword [rel g_nt], 0
    je .first
    lea rdi, [rel j_comma]
    call req_str
.first:
    inc dword [rel g_nt]
    inc dword [rel g_ntool]
    lea rdi, [rel j_tr1]
    call req_str
    mov rdi, rbx
    mov rsi, r12
    call req_id
    lea rdi, [rel j_tr2]
    call req_str
    mov rdi, rbx
    mov rsi, r12
    lea rdx, [rel k_input]
    call js_key
    mov r14, rax                        ; input object (0 = none)
    xor r15d, r15d
    test rax, rax
    jz .name
    mov rdi, rax
    call js_skip
    mov r15, rax
.name:
    mov rdi, rbx
    mov rsi, r12
    lea rdx, [rel k_name]
    call js_key
    mov r13, rax
    call cap_begin
    mov rdi, r13
    mov rsi, r14
    mov rdx, r15
    call tool_run
    call cap_end
    lea rdi, [rel j_qend]
    call req_str
    pop r15
    pop r14
    pop r13
    pop r12
    pop rbx
    ret

; req_id(rdi = object, rsi = its end): its "id" string, raw (ids are [A-Za-z0-9_-])
req_id:
    push rbx
    lea rdx, [rel k_id]
    call js_key
    test rax, rax
    jz .ret
    cmp byte [rax], '"'
    jne .ret
    mov rbx, rax
    mov rdi, rax
    call js_skip
    lea rdi, [rbx + 1]
    lea rsi, [rax - 2]
    sub rsi, rbx
    call req_mem
.ret:
    pop rbx
    ret

; parse_o -> eax = 0, or 1 (no choices[].message): OpenAI chat completions; the assistant message is rebuilt
; from its content and tool_calls, each call gets a role:tool message
parse_o:
    push rbx
    push r12
    push r13
    push r14
    push r15
    lea rdi, [rel g_resp]
    mov rsi, [rel g_rn]
    add rsi, rdi
    mov r15, rsi
    lea rdx, [rel k_choices]
    call js_key
    test rax, rax
    jz .bad
    cmp byte [rax], '['
    jne .bad
    mov rdi, rax
    mov rsi, r15
    lea rdx, [rel k_message]
    call js_key
    test rax, rax
    jz .bad
    cmp byte [rax], '{'
    jne .bad
    mov r12, rax
    mov rdi, rax
    call js_skip
    mov rbx, rax                        ; message end
    mov rdi, r12
    mov rsi, rbx
    lea rdx, [rel k_content]
    call js_key
    mov r13, rax                        ; content (0 = none)
    mov rdi, r12
    mov rsi, rbx
    lea rdx, [rel k_tool_calls]
    call js_key
    xor r14d, r14d
    test rax, rax
    jz .asst
    cmp byte [rax], '['
    jne .asst
    mov r14, rax                        ; tool_calls array
.asst:
    lea rdi, [rel j_asst]
    call req_str
    test r13, r13
    jz .null
    mov rdi, r13
    call js_skip
    mov rdi, r13
    mov rsi, rax
    sub rsi, r13
    call req_mem
    jmp .calls
.null:
    lea rdi, [rel j_null]
    call req_str
.calls:
    test r14, r14
    jz .closed
    lea rdi, [rel j_tcalls]
    call req_str
    mov rdi, r14
    call js_skip
    mov rbx, rax                        ; tool_calls end
    mov rdi, r14
    mov rsi, rax
    sub rsi, r14
    call req_mem
.closed:
    lea rdi, [rel j_qend + 1]
    call req_str
    test r14, r14
    jz .text
    lea r12, [r14 + 1]
.blk:
    cmp r12, rbx
    jae .text
    cmp byte [r12], '{'
    je .obj
    inc r12
    jmp .blk
.obj:
    mov rdi, r12
    call js_skip
    mov r15, rax
    mov rdi, r12
    mov rsi, rax
    call tool_o
    mov r12, r15
    jmp .blk
.text:
    cmp dword [rel g_nt], 0
    jne .ok
    test r13, r13
    jz .ok
    cmp byte [r13], '"'
    jne .ok
    mov rdi, r13
    call txt_add
.ok:
    xor eax, eax
    jmp .ret
.bad:
    mov eax, 1
.ret:
    pop r15
    pop r14
    pop r13
    pop r12
    pop rbx
    ret

; tool_o(rdi = tool call object, rsi = its end): run it, append its role:tool message
tool_o:
    push rbx
    push r12
    push r13
    push r14
    push r15
    mov rbx, rdi
    mov r12, rsi
    inc dword [rel g_nt]
    inc dword [rel g_ntool]
    lea rdi, [rel j_to1]
    call req_str
    mov rdi, rbx
    mov rsi, r12
    call req_id
    lea rdi, [rel j_tr2]
    call req_str
    xor r13d, r13d                      ; name
    xor r14d, r14d                      ; arguments object
    xor r15d, r15d
    mov rdi, rbx
    mov rsi, r12
    lea rdx, [rel k_function]
    call js_key
    test rax, rax
    jz .run
    mov rbx, rax
    mov rdi, rax
    call js_skip
    mov r12, rax
    mov rdi, rbx
    mov rsi, r12
    lea rdx, [rel k_name]
    call js_key
    mov r13, rax
    mov rdi, rbx
    mov rsi, r12
    lea rdx, [rel k_arguments]
    call js_key
    test rax, rax
    jz .run
    cmp byte [rax], '{'                 ; some servers send an object
    je .obj
    cmp byte [rax], '"'                 ; the standard: JSON text in a string
    jne .run
    mov rdi, rax
    lea rsi, [rel g_args]
    mov edx, ARGS_MAX
    call js_str
    lea r14, [rel g_args]
    lea r15, [r14 + rax]
    jmp .run
.obj:
    mov r14, rax
    mov rdi, rax
    call js_skip
    mov r15, rax
.run:
    call cap_begin
    mov rdi, r13
    mov rsi, r14
    mov rdx, r15
    call tool_run
    call cap_end
    lea rdi, [rel j_qend]
    call req_str
    pop r15
    pop r14
    pop r13
    pop r12
    pop rbx
    ret

; ---------------------------------------------------------------- tools

; tool_run(rdi = JSON name string or 0, rsi = input object or 0, rdx = its end): the result text, appended to the
; output buffer
tool_run:
    push rbx
    push r12
    push r13
    mov rbx, rdi
    mov r12, rsi
    mov r13, rdx
    test rbx, rbx
    jz .unknown
    mov rdi, rbx
    lea rsi, [rel n_lookup]
    call tool_is
    jnz .lookup
    mov rdi, rbx
    lea rsi, [rel n_image]
    call tool_is
    jnz .image
    mov rdi, rbx
    lea rsi, [rel n_dose]
    call tool_is
    jnz .dose
    mov rdi, rbx
    lea rsi, [rel n_abx]
    call tool_is
    jnz .abx
    mov rdi, rbx
    lea rsi, [rel n_di]
    call tool_is
    jnz .di
    mov rdi, rbx
    lea rsi, [rel n_dec]
    call tool_is
    jnz .dec
    mov rdi, rbx
    lea rsi, [rel n_bank]
    call tool_is
    jnz .bank
.unknown:
    lea rdi, [rel s_e_tool]
    call out_str
    jmp .ret
.lookup:
    lea rdx, [rel k_query]
    call .str
    lea rdi, [rel g_tq]
    mov esi, eax
    call chat_answer
    test byte [rel g_qf], QF_TW | QF_TN ; the teeth it resolved are harness-given from now on
    jz .ret
    mov rax, [rel g_tt]
    cmp rax, -1
    je .ret
    or [rel g_tallow], rax
    jmp .ret
.image:
    mov rdi, r12
    mov rsi, r13
    lea rdx, [rel k_path]
    lea rcx, [rel g_tpath]
    mov r8d, LINE_MAX
    call in_str
    mov edi, eax
    call img_tool
    jmp .ret
.dose:
    call .weight
    mov rdi, r12
    mov rsi, r13
    lea rdx, [rel k_cardiac]
    call js_key_in
    xor edi, edi
    test rax, rax
    jz .dose_go
    cmp byte [rax], 't'
    sete dil
.dose_go:
    movss xmm0, [rel g_kg]
    call la_dose
    jmp .ret
.abx:
    call .weight
    movss xmm0, [rel g_kg]
    call ab_run
    jmp .ret
.di:
    lea rdx, [rel k_drugs]
    call .str
    lea rdi, [rel g_tq]
    mov esi, eax
    call di_run
    jmp .ret
.bank:
    lea rdx, [rel k_query]
    call .str
    lea rdi, [rel g_tq]
    mov esi, eax
    mov edx, 5
    mov ecx, 900
    call bank_answer
    jmp .ret
.dec:                                   ; "framework answers" -> decide.asm's one-line form
    lea rdx, [rel k_framework]
    mov rdi, r12
    mov rsi, r13
    lea rcx, [rel g_dline]
    mov r8d, 32
    call in_str
    lea rcx, [rel g_dline]
    mov byte [rcx + rax], ' '
    lea rcx, [rcx + rax + 1]
    mov [rel g_oend], rcx
    mov rdi, r12
    mov rsi, r13
    lea rdx, [rel k_answers]
    mov r8d, LINE_MAX - 64
    call in_str
    mov rsi, [rel g_oend]
    add rsi, rax
    lea rdi, [rel g_dline]
    sub rsi, rdi
    call dec_text
.ret:
    pop r13
    pop r12
    pop rbx
    ret
.str:                                   ; rdx = key: its string into g_tq -> eax = length
    mov rdi, r12
    mov rsi, r13
    lea rcx, [rel g_tq]
    mov r8d, QMAX + 8
    jmp in_str
.weight:                                ; g_kg = weight_kg (0 when missing)
    mov rdi, r12
    mov rsi, r13
    lea rdx, [rel k_weight]
    call js_key_in
    xorps xmm0, xmm0
    test rax, rax
    jz .w
    mov rdi, rax
    call parse_num
.w:
    movss [rel g_kg], xmm0
    ret

; tool_is(rdi = JSON string, rsi = name) -> ZF clear (jnz) when the string is exactly the name
tool_is:
    cmp byte [rdi], '"'
    jne .no
    inc rdi
    call str_pfx
    test eax, eax
    jz .no
    cmp byte [rdi], '"'
    jne .no
    or eax, 1                           ; ZF clear
    ret
.no:
    xor eax, eax                        ; ZF set
    ret

; in_str(rdi = object or 0, rsi = its end, rdx = key, rcx = buffer, r8 = its size) -> eax = the key's string
; value, decoded into the buffer (0 and an empty buffer when missing)
in_str:
    push rbx
    push r12
    sub rsp, 8
    mov rbx, rcx
    mov r12, r8
    mov byte [rbx], 0
    call js_key_in
    test rax, rax
    jz .none
    cmp byte [rax], '"'
    jne .none
    mov rdi, rax
    mov rsi, rbx
    mov rdx, r12
    call js_str
    jmp .ret
.none:
    xor eax, eax
.ret:
    add rsp, 8
    pop r12
    pop rbx
    ret

; img_tool(edi = path length in g_tpath): analyse it (the TUI's own Analyze step, or S0-S3 silently in the CLI),
; then the summary of its results
img_tool:
    push rbx
    test edi, edi
    jnz .go
    lea rdi, [rel s_e_path]
    call out_str
    jmp .ret
.go:
    lea rax, [rel g_tpath]
    mov [rel g_img_path], rax
    xor eax, eax
    mov [rel g_W], eax
    mov [rel g_H], eax
    mov [rel g_have], al
    cmp byte [rel g_tui], 0
    je .cli
    call tui_analyze
    jmp .sum
.cli:
    mov edi, 1                          ; what is pending goes out before any stage error does
    call out_flush
    cmp qword [rel g_wptr], 0
    jne .s1
    call stage0
    test eax, eax
    jnz .sum
.s1:
    call stage1
    cmp eax, 2
    je .sum
    mov byte [rel g_have], 1
    test eax, eax
    jnz .sum
    call stage2
    call stage3
    mov byte [rel g_have], 2
.sum:
    xor eax, eax                        ; the stages used the output buffer: the result starts afresh
    mov [rel g_opos], rax
    mov [rel g_cap], rax
    cmp byte [rel g_have], 0
    jne .ans
    lea rdi, [rel s_e_img]
    call out_str
    lea rdi, [rel g_tpath]
    call out_str
    lea rdi, [rel s_e_img2]
    call out_str
    jmp .ret
.ans:
    lea rdi, [rel s_q_summary]
    mov esi, 7
    call chat_answer
.ret:
    pop rbx
    ret

; cap_begin: harness output from here on is a tool result (no "# A " line prefix)
cap_begin:
    mov rax, [rel g_cpfx]
    mov [rel g_cpfx_save], rax
    mov qword [rel g_cpfx], 0
    mov rax, [rel g_opos]
    mov [rel g_cap], rax
    ret

; cap_end: JSON-escape the captured output into the request and drop it from the output buffer
cap_end:
    push rbx
    mov rbx, [rel g_cap]
    mov rax, [rel g_cpfx_save]
    mov [rel g_cpfx], rax
    lea rdi, [rel g_obuf]
    add rdi, rbx
    mov rsi, [rel g_opos]
    sub rsi, rbx
    call req_esc
    mov [rel g_opos], rbx
    pop rbx
    ret

; txt_add(rdi = JSON string): append its text to g_txt (blocks separated by a newline)
txt_add:
    mov rax, [rel g_txtlen]
    test rax, rax
    jz .go
    cmp rax, TXT_MAX - 16
    jae .ret
    lea rcx, [rel g_txt]
    mov byte [rcx + rax], 10
    inc rax
    mov [rel g_txtlen], rax
.go:
    lea rsi, [rel g_txt]
    add rsi, rax
    mov edx, TXT_MAX
    sub rdx, rax
    call js_str
    add [rel g_txtlen], rax
.ret:
    ret

; la_dose(xmm0 = body weight kg, edi = 1 with cardiovascular disease): the labeled maxima for that weight
la_dose:
    push rbx
    sub rsp, 16                         ; [rsp] kg, +4 epinephrine cap, +8 scratch, +12 cartridge limit
    movss [rsp], xmm0
    call kg_ok
    jz .bad
    movss xmm1, [rel f_epi_ok]
    test edi, edi
    jz .cap
    movss xmm1, [rel f_epi_cv]
.cap:
    movss [rsp + 4], xmm1
    lea rdi, [rel s_la_hdr1]
    call out_str
    movss xmm0, [rsp]
    call out_f3
    lea rdi, [rel s_la_hdr2]
    call out_str
    movss xmm0, [rsp + 4]
    call out_f3
    lea rdi, [rel s_la_hdr3]
    call out_str
    lea rbx, [rel la_rows]
.row:
    mov rdi, rbx
    call out_str
    lea rdi, [rel s_la_max]
    call out_str
    movss xmm0, [rbx + 96]              ; mg/kg x kg, at most the absolute maximum ...
    mulss xmm0, [rsp]
    minss xmm0, [rbx + 100]
    movss xmm1, [rbx + 104]             ; ... which applies outright from its weight (prilocaine: 70 kg)
    xorps xmm2, xmm2
    comiss xmm1, xmm2
    jbe .mx
    movss xmm2, [rsp]
    comiss xmm2, xmm1
    jb .mx
    movss xmm0, [rbx + 100]
.mx:
    movss [rsp + 8], xmm0
    call out_f3
    lea rdi, [rel s_la_mg]
    call out_str
    movss xmm0, [rsp + 8]
    divss xmm0, [rbx + 108]
    call floor1
    movss [rsp + 12], xmm0
    call out_f3
    lea rdi, [rel s_la_carts]
    call out_str
    xorps xmm1, xmm1
    comiss xmm1, [rbx + 116]
    jae .conv                           ; no labeled epinephrine limit
    lea rdi, [rel s_la_lbl]
    call out_str
    movss xmm0, [rbx + 116]
    mulss xmm0, [rsp]
    divss xmm0, [rbx + 112]
    call floor1
    movss [rsp + 8], xmm0
    call out_f3
    lea rdi, [rel s_la_carts]
    call out_str
    movss xmm0, [rsp + 12]
    minss xmm0, [rsp + 8]
    movss [rsp + 12], xmm0
.conv:
    xorps xmm1, xmm1
    comiss xmm1, [rbx + 112]
    jae .eol                            ; plain solution
    lea rdi, [rel s_la_epi]
    call out_str
    movss xmm0, [rsp + 4]
    divss xmm0, [rbx + 112]
    call floor1
    movss [rsp + 8], xmm0
    call out_f3
    lea rdi, [rel s_la_carts]
    call out_str
    lea rdi, [rel s_la_lim]
    call out_str
    movss xmm0, [rsp + 12]
    minss xmm0, [rsp + 8]
    call out_f3
    lea rdi, [rel s_la_carts]
    call out_str
.eol:
    mov edi, 10
    call out_chr
    add rbx, 128
    lea rax, [rel la_end]
    cmp rbx, rax
    jb .row
    lea rdi, [rel s_la_foot]
    call out_str
    jmp .ret
.bad:
    lea rdi, [rel s_la_bad]
    call out_str
.ret:
    add rsp, 16
    pop rbx
    ret

; kg_ok(xmm0) -> ZF clear (jnz) when 1 <= kg <= 300 (NaN fails)
kg_ok:
    comiss xmm0, [rel f_one]
    jb .no
    comiss xmm0, [rel f_300]
    ja .no
    or eax, 1
    ret
.no:
    xor eax, eax
    ret

; ab_run(xmm0 = body weight kg): the AHA 2021 indications and regimens, doses for that weight
ab_run:
    push rbx
    sub rsp, 16
    movss [rsp], xmm0
    call kg_ok
    jnz .ok
    lea rdi, [rel s_la_bad]
    call out_str
    jmp .ret
.ok:
    lea rdi, [rel s_ab_hdr]
    call out_str
    movss xmm0, [rsp]
    call out_f3
    lea rdi, [rel s_ab_kg]
    call out_str
    lea rbx, [rel ab_rows]
.row:
    mov rdi, rbx
    call out_str
    movss xmm0, [rbx + 84]              ; mg/kg x kg, never above the adult dose ...
    mulss xmm0, [rsp]
    minss xmm0, [rbx + 88]
    movss xmm1, [rbx + 92]              ; ... which applies outright from its weight (doxycycline: 45 kg)
    xorps xmm2, xmm2
    comiss xmm1, xmm2
    jbe .dose
    movss xmm2, [rsp]
    comiss xmm2, xmm1
    jb .dose
    movss xmm0, [rbx + 88]
.dose:
    cvtss2si edi, xmm0                  ; nearest mg (float error must not drop 44 to 43)
    call out_u32
    lea rdi, [rbx + 96]
    call out_str
    mov edi, 10
    call out_chr
    add rbx, 112
    lea rax, [rel ab_end]
    cmp rbx, rax
    jb .row
    lea rdi, [rel s_ab_foot]
    call out_str
.ret:
    add rsp, 16
    pop rbx
    ret

; di_norm(rdi = text, esi = length, edx = 1 to append): g_dq = " words " in lower case (every other byte a blank)
di_norm:
    lea r9, [rel g_dq]
    test edx, edx
    jz .fresh
.end:
    cmp byte [r9], 0
    je .go
    inc r9
    jmp .end
.fresh:
    mov byte [r9], ' '
    inc r9
.go:
    lea r10, [rel g_dq + DQ_BYTES - 8]
    xor ecx, ecx
.n:
    cmp ecx, esi
    jae .nend
    cmp r9, r10
    jae .nend
    movzx eax, byte [rdi + rcx]
    lea r8d, [rax - 'A']
    cmp r8d, 25
    ja .lc
    add eax, 32
.lc:
    lea r8d, [rax - 'a']
    cmp r8d, 25
    jbe .keep
    lea r8d, [rax - '0']
    cmp r8d, 9
    jbe .keep
    mov eax, ' '
.keep:
    mov [r9], al
    inc r9
    inc ecx
    jmp .n
.nend:
    mov word [r9], ' '                  ; " " + NUL
    ret

; di_pairs(rdi = heading): when g_dq names both drugs of any interaction row, the heading and those rows
di_pairs:
    push rbx
    mov rbx, rdi
    mov edi, 3
    call di_pass
    test eax, eax
    jz .ret
    mov rdi, rbx
    call a_text
    mov edi, 2
    call di_pass
.ret:
    pop rbx
    ret

; di_run(rdi = drug list, esi = length): the table rows naming two of the drugs (else rows naming one)
di_run:
    push rbx
    xor edx, edx
    call di_norm
    lea rdi, [rel s_di_hdr]
    call out_str
    mov edi, 2
    call di_pass
    test eax, eax
    jnz .ret
    mov edi, 1
    call di_pass
    test eax, eax
    jz .none
    mov edi, 0
    call di_pass
    jmp .ret
.none:
    lea rdi, [rel s_di_none]
    call out_str
.ret:
    pop rbx
    ret

; di_pass(edi = 2: print rows naming a drug on both sides, 1: count rows naming one, 0: print those) -> eax rows
di_pass:
    push rbx
    push r12
    push r13
    push r14
    push r15
    mov r14d, edi
    xor r15d, r15d
    lea rbx, [rel di_tab]
.row:
    cmp byte [rbx], 0
    je .ret
    mov rdi, rbx
    call side_hit
    mov r12d, eax
    mov rdi, rbx
    call str_end
    lea r13, [rax + 1]                  ; side B
    mov rdi, r13
    call side_hit
    add r12d, eax
    mov rdi, r13
    call str_end
    lea r13, [rax + 1]                  ; the text
    cmp r14d, 2
    jae .both                           ; 2 print pairs, 3 count pairs
    test r12d, r12d
    jz .next
    jmp .hit
.both:
    cmp r12d, 2
    jne .next
.hit:
    inc r15d
    cmp r14d, 1
    je .next
    cmp r14d, 3
    je .next
    call a_line
    lea rdi, [rel s_di_bul]
    call out_str
    mov rdi, r13
    call out_str
    call a_end
.next:
    mov rdi, r13
    call str_end
    lea rbx, [rax + 1]
    jmp .row
.ret:
    cmp r14d, 1
    jne .r
    test r15d, r15d
    jz .r
    lea rdi, [rel s_di_one]
    call out_str
.r:
    mov eax, r15d
    pop r15
    pop r14
    pop r13
    pop r12
    pop rbx
    ret

; side_hit(rdi = " name name ... ") -> eax = 1 when " name " occurs in g_dq
side_hit:
    push rbx
    mov rbx, rdi
.name:
    cmp byte [rbx + 1], 0
    je .no
    lea rdx, [rbx + 1]
.e:
    cmp byte [rdx], ' '
    je .got
    inc rdx
    jmp .e
.got:
    lea rcx, [rdx + 1]
    sub rcx, rbx                        ; " name " length
    lea rsi, [rel g_dq]
.s:
    cmp byte [rsi], 0
    je .next
    xor r8d, r8d
.c:
    cmp r8, rcx
    je .yes
    mov al, [rsi + r8]
    test al, al
    jz .next
    cmp al, [rbx + r8]
    jne .adv
    inc r8
    jmp .c
.adv:
    inc rsi
    jmp .s
.next:
    mov rbx, rdx
    jmp .name
.yes:
    mov eax, 1
    pop rbx
    ret
.no:
    xor eax, eax
    pop rbx
    ret

; str_end(rdi) -> rax = its NUL
str_end:
    mov rax, rdi
.l:
    cmp byte [rax], 0
    je .r
    inc rax
    jmp .l
.r:
    ret

; floor1(xmm0) -> xmm0 rounded down to 0.1 (a maximum never rounds up)
floor1:
    mulss xmm0, [rel f_10]
    addss xmm0, [rel f_eps]             ; 7.0 computed as 6.99999 stays 7.0
    roundss xmm0, xmm0, 1
    divss xmm0, [rel f_10]
    ret

; parse_num(rdi = JSON number) -> xmm0 (digits [. digits]; anything else ends it)
parse_num:
    xor eax, eax
    mov ecx, 1
    xor r8d, r8d                        ; after the point
.c:
    movzx edx, byte [rdi]
    inc rdi
    cmp edx, '.'
    jne .d
    test r8d, r8d
    jnz .end
    inc r8d
    jmp .c
.d:
    sub edx, '0'
    cmp edx, 9
    ja .end
    cmp eax, 10000000
    jae .c
    test r8d, r8d
    jz .acc
    cmp ecx, 100000
    jae .c
    imul ecx, ecx, 10
.acc:
    imul eax, eax, 10
    add eax, edx
    jmp .c
.end:
    cvtsi2ss xmm0, eax
    cvtsi2ss xmm1, ecx
    divss xmm0, xmm1
    ret


; ---------------------------------------------------------------- streaming (SSE)

; sse_reset: empty stream state for the next request
sse_reset:
    xor eax, eax
    mov [rel g_sev], eax
    mov [rel g_sat], rax
    mov [rel g_slast], rax
    mov [rel g_sfr], al
    mov dword [rel g_live_slot], -1
    lea rdi, [rel g_skind]
    mov ecx, SSLOTS
    rep stosb
    lea rdi, [rel g_slen]
    mov ecx, SSLOTS
    rep stosd
    lea rdi, [rel g_ssiglen]
    mov ecx, SSLOTS
    rep stosd
    ret

; sse_feed: split the newly received bytes of g_resp into lines; each "data:" line is one event. In the TUI the live
; text is redrawn at most every LIVE_FRAME us.
sse_feed:
    cmp byte [rel g_stream], 0
    je .r0
    push rbx
    push r12
    push r13
    lea rbx, [rel g_resp]
.line:
    mov r12, [rel g_sat]
    mov rcx, r12
.f:
    cmp rcx, [rel g_rn]
    jae .frame
    cmp byte [rbx + rcx], 10
    je .nl
    inc rcx
    jmp .f
.nl:
    lea rax, [rcx + 1]
    mov [rel g_sat], rax
    mov r13, rcx
    cmp r13, r12
    jbe .line
    cmp byte [rbx + r13 - 1], 13
    jne .cr
    dec r13
.cr:
    mov rax, r13
    sub rax, r12
    cmp rax, 5
    jb .line
    cmp dword [rbx + r12], 'data'
    jne .line
    cmp byte [rbx + r12 + 4], ':'
    jne .line
    lea rdi, [rbx + r12 + 5]
    cmp byte [rdi], ' '
    jne .ev
    inc rdi
.ev:
    lea rsi, [rbx + r13]
    call sse_event
    jmp .line
.frame:
    cmp byte [rel g_tui], 0
    je .ret
    call os_ticks_us
    mov rcx, rax
    sub rcx, [rel g_slast]
    cmp rcx, LIVE_FRAME
    jb .ret
    mov [rel g_slast], rax
    call tui_frame
.ret:
    pop r13
    pop r12
    pop rbx
.r0:
    ret

; sse_slot(edi = slot) -> rax = its data, rdx = its length field
sse_slot:
    mov eax, edi
    imul rax, rax, SDATA
    lea rcx, [rel g_sdata]
    add rax, rcx
    lea rdx, [rel g_slen]
    lea rdx, [rdx + rdi*4]
    ret

; sse_append(edi = slot, rsi = JSON string value): its decoded text appended to the slot
sse_append:
    push rbx
    push r12
    sub rsp, 8
    mov ebx, edi
    mov r12, rsi
    call sse_slot
    mov ecx, [rdx]
    mov r8d, SDATA - 16
    sub r8d, ecx
    jle .ret
    lea rsi, [rax + rcx]
    mov rdi, r12
    mov edx, r8d
    call js_str
    lea rdx, [rel g_slen]
    add [rdx + rbx*4], eax
.ret:
    add rsp, 8
    pop r12
    pop rbx
    ret

; sse_label(rdi = spinner label): what the TUI spinner says while the stream runs
sse_label:
    cmp byte [rel g_tui], 0
    je .r
    mov [rel g_busy], rdi
.r:
    ret

; js_uint(rax = JSON number) -> eax (digits only; 0 when none)
js_uint:
    mov rcx, rax
    xor eax, eax
.d:
    movzx edx, byte [rcx]
    sub edx, '0'
    cmp edx, 9
    ja .r
    imul eax, eax, 10
    add eax, edx
    inc rcx
    jmp .d
.r:
    ret

; sse_index(rdi = object, rsi = its end) -> eax = its "index" clamped to 0..SSLOTS-2, -1 when out of range
sse_index:
    lea rdx, [rel k_index]
    call js_key
    test rax, rax
    jz .zero
    call js_uint
    cmp eax, SSLOTS - 2
    jbe .r
    mov eax, -1
.r:
    ret
.zero:
    xor eax, eax
    ret

; sse_event(rdi = JSON event, rsi = its end): fold one streamed event into the slots
sse_event:
    push rbx
    push r12
    push r13
    push r14
    push r15
    mov rbx, rdi
    mov r12, rsi
    inc dword [rel g_sev]
    cmp byte [rel g_fmt], 0
    jne .oai
    ; ---- Anthropic Messages events
    mov rdi, rbx
    mov rsi, r12
    lea rdx, [rel k_type]
    call js_key
    test rax, rax
    jz .ret
    mov r13, rax
    mov rdi, rax
    lea rsi, [rel v_cbs]
    call str_pfx
    test eax, eax
    jnz .astart
    mov rdi, r13
    lea rsi, [rel v_cbd]
    call str_pfx
    test eax, eax
    jnz .adelta
    mov rdi, r13
    lea rsi, [rel v_md]
    call str_pfx
    test eax, eax
    jz .ret
    mov rdi, rbx                        ; message_delta: stop_reason
    mov rsi, r12
    lea rdx, [rel k_stop_a]
    jmp .reason
.astart:
    mov rdi, rbx
    mov rsi, r12
    call sse_index
    test eax, eax
    js .ret
    mov r14d, eax
    mov rdi, rbx
    mov rsi, r12
    lea rdx, [rel k_cblock]
    call js_key
    test rax, rax
    jz .ret
    cmp byte [rax], '{'
    jne .ret
    mov r15, rax
    mov rdi, rax
    call js_skip
    mov r13, rax                        ; block end
    mov rdi, r15
    mov rsi, r13
    lea rdx, [rel k_type]
    call js_key
    test rax, rax
    jz .raw
    mov rbx, rax
    mov rdi, rax
    lea rsi, [rel v_text]
    call str_pfx
    test eax, eax
    jz .s2
    lea rcx, [rel g_skind]
    mov byte [rcx + r14], 1
    mov [rel g_live_slot], r14d
    jmp .ret
.s2:
    mov rdi, rbx
    lea rsi, [rel v_tool_use]
    call str_pfx
    test eax, eax
    jz .s3
    lea rcx, [rel g_skind]
    mov byte [rcx + r14], 2
    mov rdi, r15
    mov rsi, r13
    mov edx, r14d
    call sse_idname
    jmp .ret
.s3:
    mov rdi, rbx
    lea rsi, [rel v_thinking]
    call str_pfx
    test eax, eax
    jz .raw
    lea rcx, [rel g_skind]
    mov byte [rcx + r14], 3
    lea rdi, [rel s_busy_think]
    call sse_label
    jmp .ret
.raw:                                   ; any other block (no deltas): kept as it came
    lea rcx, [rel g_skind]
    mov byte [rcx + r14], 4
    mov edi, r14d
    call sse_slot
    mov rcx, r13
    sub rcx, r15
    cmp rcx, SDATA - 16
    ja .ret
    mov [rdx], ecx
    mov rdi, rax
    mov rsi, r15
    rep movsb
    jmp .ret
.adelta:
    mov rdi, rbx
    mov rsi, r12
    call sse_index
    test eax, eax
    js .ret
    mov r14d, eax
    mov rdi, rbx
    mov rsi, r12
    lea rdx, [rel k_delta]
    call js_key
    test rax, rax
    jz .ret
    mov r15, rax
    mov rdi, rax
    call js_skip
    mov r13, rax
    mov rdi, r15
    mov rsi, r13
    lea rdx, [rel k_type]
    call js_key
    test rax, rax
    jz .ret
    mov rbx, rax
    mov rdi, rax
    lea rsi, [rel v_text_delta]
    call str_pfx
    test eax, eax
    jz .d2
    lea rdx, [rel k_text]
    lea rdi, [rel s_busy_write]
    call sse_label
    mov [rel g_live_slot], r14d
    jmp .dappend
.d2:
    mov rdi, rbx
    lea rsi, [rel v_input_delta]
    call str_pfx
    test eax, eax
    jz .d3
    lea rdx, [rel k_partial]
    jmp .dappend
.d3:
    mov rdi, rbx
    lea rsi, [rel v_think_delta]
    call str_pfx
    test eax, eax
    jz .d4
    lea rdx, [rel k_thinking]
    jmp .dappend
.d4:
    mov rdi, rbx
    lea rsi, [rel v_sig_delta]
    call str_pfx
    test eax, eax
    jz .ret
    mov rdi, r15                        ; the signature: decoded into the slot's signature buffer
    mov rsi, r13
    lea rdx, [rel k_signature]
    call js_key
    test rax, rax
    jz .ret
    cmp byte [rax], '"'
    jne .ret
    mov rdi, rax
    mov eax, r14d
    imul rax, rax, SSIG
    lea rsi, [rel g_ssig]
    add rsi, rax
    lea rcx, [rel g_ssiglen]
    mov eax, [rcx + r14*4]
    add rsi, rax
    mov edx, SSIG - 16
    sub edx, eax
    jle .ret
    call js_str
    lea rcx, [rel g_ssiglen]
    add [rcx + r14*4], eax
    jmp .ret
.dappend:                               ; rdx = the delta's string key
    mov rdi, r15
    mov rsi, r13
    call js_key
    test rax, rax
    jz .ret
    cmp byte [rax], '"'
    jne .ret
    mov edi, r14d
    mov rsi, rax
    call sse_append
    jmp .ret
    ; ---- OpenAI chat completions chunks
.oai:
    mov rdi, rbx
    mov rsi, r12
    lea rdx, [rel k_choices]
    call js_key
    test rax, rax
    jz .ret
    cmp byte [rax], '['
    jne .ret
    mov r13, rax
    mov rdi, rax
    mov rsi, r12
    lea rdx, [rel k_delta]
    call js_key
    test rax, rax
    jz .ofr
    cmp byte [rax], '{'
    jne .ofr
    mov r14, rax
    mov rdi, rax
    call js_skip
    mov r15, rax
    mov rdi, r14                        ; content
    mov rsi, r15
    lea rdx, [rel k_content]
    call js_key
    test rax, rax
    jz .orsn
    cmp byte [rax], '"'
    jne .orsn
    cmp byte [rax + 1], '"'
    je .orsn
    lea rcx, [rel g_skind]
    mov byte [rcx + SSLOTS - 1], 1
    mov dword [rel g_live_slot], SSLOTS - 1
    mov edi, SSLOTS - 1
    mov rsi, rax
    call sse_append
    lea rdi, [rel s_busy_write]
    call sse_label
.orsn:
    mov rdi, r14                        ; reasoning (LM Studio, llama.cpp): the spinner says so
    mov rsi, r15
    lea rdx, [rel k_reasoning]
    call js_key
    test rax, rax
    jz .otc
    cmp byte [rax], '"'
    jne .otc
    cmp byte [rax + 1], '"'
    je .otc
    lea rdi, [rel s_busy_think]
    call sse_label
.otc:
    mov rdi, r14                        ; tool_calls fragments
    mov rsi, r15
    lea rdx, [rel k_tool_calls]
    call js_key
    test rax, rax
    jz .ofr
    cmp byte [rax], '['
    jne .ofr
    mov rbx, rax
    mov rdi, rax
    call js_skip
    mov r15, rax                        ; array end
.oc:
    inc rbx
    cmp rbx, r15
    jae .ofr
    cmp byte [rbx], '{'
    jne .oc
    mov rdi, rbx
    call js_skip
    mov r14, rax                        ; object end
    mov rdi, rbx
    mov rsi, r14
    call sse_index
    test eax, eax
    js .onext
    mov ecx, eax
    lea rdx, [rel g_skind]
    mov byte [rdx + rcx], 2
    mov rdi, rbx
    mov rsi, r14
    mov edx, eax
    call sse_idname
    mov rdi, rbx                        ; its arguments fragment
    mov rsi, r14
    call sse_args
.onext:
    mov rbx, r14
    dec rbx
    jmp .oc
.ofr:
    mov rdi, r13
    mov rsi, r12
    lea rdx, [rel k_stop_o]
.reason:                                ; rdx = finish_reason / stop_reason key
    call js_key
    test rax, rax
    jz .ret
    cmp byte [rax], '"'
    jne .ret
    mov rdi, rax
    lea rsi, [rel g_sfr]
    mov edx, 64
    call js_str
.ret:
    pop r15
    pop r14
    pop r13
    pop r12
    pop rbx
    ret

; sse_idname(rdi = tool call / block object, rsi = its end, edx = slot): its id and name (function.name for OpenAI)
; into the slot when present and not empty
sse_idname:
    push rbx
    push r12
    push r13
    mov rbx, rdi
    mov r12, rsi
    mov r13d, edx
    mov rdi, rbx
    mov rsi, r12
    lea rdx, [rel k_id]
    call js_key
    test rax, rax
    jz .name
    cmp byte [rax], '"'
    jne .name
    cmp byte [rax + 1], '"'
    je .name
    mov rdi, rax
    imul rsi, r13, 96
    lea rcx, [rel g_sid]
    add rsi, rcx
    mov edx, 96
    call js_str
.name:
    mov rdi, rbx                        ; OpenAI: inside "function"
    mov rsi, r12
    lea rdx, [rel k_function]
    call js_key
    test rax, rax
    jz .top
    cmp byte [rax], '{'
    jne .top
    mov rbx, rax
    mov rdi, rax
    call js_skip
    mov r12, rax
.top:
    mov rdi, rbx
    mov rsi, r12
    lea rdx, [rel k_name]
    call js_key
    test rax, rax
    jz .ret
    cmp byte [rax], '"'
    jne .ret
    cmp byte [rax + 1], '"'
    je .ret
    mov rdi, rax
    imul rsi, r13, 96
    lea rcx, [rel g_sname]
    add rsi, rcx
    mov edx, 96
    call js_str
.ret:
    pop r13
    pop r12
    pop rbx
    ret

; sse_args(rdi = OpenAI tool call fragment, rsi = its end): its function.arguments text appended to its slot
sse_args:
    push rbx
    push r12
    push r13
    mov rbx, rdi
    mov r12, rsi
    call sse_index
    test eax, eax
    js .ret
    mov r13d, eax
    mov rdi, rbx
    mov rsi, r12
    lea rdx, [rel k_function]
    call js_key
    test rax, rax
    jz .ret
    cmp byte [rax], '{'
    jne .ret
    mov rbx, rax
    mov rdi, rax
    call js_skip
    mov rsi, rax
    mov rdi, rbx
    lea rdx, [rel k_arguments]
    call js_key
    test rax, rax
    jz .ret
    cmp byte [rax], '"'
    jne .ret
    mov edi, r13d
    mov rsi, rax
    call sse_append
.ret:
    pop r13
    pop r12
    pop rbx
    ret

; sse_finish: the streamed slots as the plain (non-streaming) response, built at the request's tail and copied into
; g_resp, so parse_a / parse_o read it unchanged
sse_finish:
    push rbx
    push r12
    push r13
    mov r12, [rel g_rlen]
    cmp byte [rel g_fmt], 0
    jne .oai
    lea rdi, [rel j_sa1]
    call req_str
    xor ebx, ebx
    xor r13d, r13d
.ab:
    cmp ebx, SSLOTS
    jae .aend
    lea rax, [rel g_skind]
    movzx eax, byte [rax + rbx]
    test eax, eax
    jz .anext
    test r13d, r13d
    jz .a0
    lea rdi, [rel j_comma]
    call req_str
.a0:
    inc r13d
    lea rcx, [rel g_skind]
    movzx eax, byte [rcx + rbx]
    cmp eax, 1
    je .atext
    cmp eax, 2
    je .atool
    cmp eax, 3
    je .athink
    mov edi, ebx                        ; 4: raw block
    call sse_slot
    mov rdi, rax
    mov esi, [rdx]
    call req_mem
    jmp .anext
.atext:
    lea rdi, [rel j_sbt]
    call req_str
    mov edi, ebx
    call .esc
    lea rdi, [rel j_qend]
    call req_str
    jmp .anext
.atool:
    lea rdi, [rel j_sbu1]
    call req_str
    imul rdi, rbx, 96
    lea rax, [rel g_sid]
    add rdi, rax
    call req_esc_str
    lea rdi, [rel j_sbu2]
    call req_str
    imul rdi, rbx, 96
    lea rax, [rel g_sname]
    add rdi, rax
    call req_esc_str
    lea rdi, [rel j_sbu3]
    call req_str
    mov edi, ebx
    call sse_slot
    mov esi, [rdx]
    test esi, esi
    jz .anoin
    mov rdi, rax
    call req_mem
    jmp .aclose
.anoin:
    lea rdi, [rel j_braces]
    call req_str
.aclose:
    lea rdi, [rel j_qend + 1]
    call req_str
    jmp .anext
.athink:
    lea rdi, [rel j_sbk1]
    call req_str
    mov edi, ebx
    call .esc
    lea rdi, [rel j_sbk2]
    call req_str
    imul rdi, rbx, SSIG
    lea rax, [rel g_ssig]
    add rdi, rax
    lea rax, [rel g_ssiglen]
    mov esi, [rax + rbx*4]
    call req_esc
    lea rdi, [rel j_qend]
    call req_str
.anext:
    inc ebx
    jmp .ab
.aend:
    lea rdi, [rel j_sa2]
    call req_str
    lea rdi, [rel g_sfr]
    call req_esc_str
    lea rdi, [rel j_qend]
    call req_str
    jmp .copy
.oai:
    lea rdi, [rel j_so1]
    call req_str
    lea rax, [rel g_skind]
    cmp byte [rax + SSLOTS - 1], 1
    jne .onull
    mov edi, SSLOTS - 1
    call sse_slot
    cmp dword [rdx], 0
    je .onull
    lea rdi, [rel j_quote]
    call req_str
    mov edi, SSLOTS - 1
    call .esc
    lea rdi, [rel j_quote]
    call req_str
    jmp .ocalls
.onull:
    lea rdi, [rel j_null]
    call req_str
.ocalls:
    xor ebx, ebx
    xor r13d, r13d
.oc:
    cmp ebx, SSLOTS - 1
    jae .oend
    lea rax, [rel g_skind]
    cmp byte [rax + rbx], 2
    jne .onext
    lea rdi, [rel j_tcalls]
    lea rax, [rel j_comma]
    test r13d, r13d
    cmovnz rdi, rax
    call req_str
    test r13d, r13d
    jnz .o1
    lea rdi, [rel j_lbr]
    call req_str
.o1:
    inc r13d
    lea rdi, [rel j_stc1]
    call req_str
    imul rdi, rbx, 96
    lea rax, [rel g_sid]
    add rdi, rax
    cmp byte [rdi], 0
    je .oid
    call req_esc_str
    jmp .oname
.oid:
    lea rdi, [rel s_call]               ; servers that send no id: call_<index>
    call req_str
    mov eax, ebx
    add al, '0'
    call req_byte
.oname:
    lea rdi, [rel j_stc2]
    call req_str
    imul rdi, rbx, 96
    lea rax, [rel g_sname]
    add rdi, rax
    call req_esc_str
    lea rdi, [rel j_stc3]
    call req_str
    mov edi, ebx
    call .esc
    lea rdi, [rel j_stc4]
    call req_str
.onext:
    inc ebx
    jmp .oc
.oend:
    test r13d, r13d
    jz .ofin
    lea rdi, [rel j_rbr]
    call req_str
.ofin:
    lea rdi, [rel j_so2]
    call req_str
    lea rdi, [rel g_sfr]
    call req_esc_str
    lea rdi, [rel j_so3]
    call req_str
.copy:
    cmp byte [rel g_rovf], 0
    jne .undo
    mov rcx, [rel g_rlen]
    sub rcx, r12
    cmp rcx, RESP_MAX - 1
    jae .undo
    mov [rel g_rn], rcx
    lea rsi, [rel g_req]
    add rsi, r12
    lea rdi, [rel g_resp]
    rep movsb
    mov byte [rdi], 0
.undo:
    mov [rel g_rlen], r12
    mov byte [rel g_rovf], 0
    pop r13
    pop r12
    pop rbx
    ret
.esc:                                   ; edi = slot: its text JSON-escaped into the request
    call sse_slot
    mov rdi, rax
    mov esi, [rdx]
    jmp req_esc

; lv_stream: in the TUI's live region, the last rows of the text streaming in (wrapped to the width)
lv_stream:
    mov eax, [rel g_live_slot]
    cmp eax, -1
    je .r0
    push rbx
    push rbp
    push r12
    push r13
    push r14
    push r15
    sub rsp, 8
    mov edi, eax
    call sse_slot
    mov rbx, rax                        ; text
    mov r12d, [rdx]                     ; length
    test r12d, r12d
    jz .ret
    mov eax, [rel g_lim]                ; width
    sub eax, 4
    mov ecx, 10
    cmp eax, ecx
    cmovl eax, ecx
    mov r13d, eax
    mov eax, [rel g_trows]              ; rows shown
    sub eax, 14
    mov ecx, 3
    cmp eax, ecx
    cmovl eax, ecx
    mov ecx, 12
    cmp eax, ecx
    cmovg eax, ecx
    mov [rsp], eax
    xor r14d, r14d                      ; rows found
    xor ecx, ecx                        ; position
    mov ebp, ecx                        ; row start
    xor r15d, r15d                      ; columns in this row
.c:
    cmp ecx, r12d
    jae .last
    movzx eax, byte [rbx + rcx]
    cmp eax, 10
    je .nl
    and eax, 0xC0
    cmp eax, 0x80
    je .cont
    cmp r15d, r13d
    jb .col
    call .row                           ; wrap before this code point
    mov ebp, ecx
    xor r15d, r15d
.col:
    inc r15d
.cont:
    inc ecx
    jmp .c
.nl:
    call .row
    inc ecx
    mov ebp, ecx
    xor r15d, r15d
    jmp .c
.last:
    cmp ecx, ebp
    jbe .print
    call .row
.print:
    mov eax, r14d                       ; first row shown
    sub eax, [rsp]
    jns .p0
    xor eax, eax
.p0:
    mov r15d, eax
.p:
    cmp r15d, r14d
    jae .ret
    mov eax, r15d
    and eax, 15
    lea rcx, [rel g_lring]
    mov r12d, [rcx + rax*8]
    mov r13d, [rcx + rax*8 + 4]
    call lv_line
    mov edi, ' '
    call w_ch
    mov edi, ' '
    call w_ch
    lea rdi, [rbx + r12]
    mov esi, r13d
    call w_mem
    inc r15d
    jmp .p
.ret:
    add rsp, 8
    pop r15
    pop r14
    pop r13
    pop r12
    pop rbp
    pop rbx
.r0:
    ret
.row:                                   ; [rbp, rcx) is a row: into the ring (16 kept)
    mov eax, r14d
    and eax, 15
    lea rdx, [rel g_lring]
    mov [rdx + rax*8], ebp
    mov r8d, ecx
    sub r8d, ebp
    mov [rdx + rax*8 + 4], r8d
    inc r14d
    ret

; ---------------------------------------------------------------- LM Studio listing

; mem_find(rdi = start, rsi = end, rdx = NUL-terminated needle) -> eax = 1 when the needle occurs in [start, end)
mem_find:
.s:
    xor ecx, ecx
.c:
    movzx eax, byte [rdx + rcx]
    test eax, eax
    jz .yes
    lea r8, [rdi + rcx]
    cmp r8, rsi
    jae .no
    cmp al, [r8]
    jne .adv
    inc ecx
    jmp .c
.adv:
    inc rdi
    cmp rdi, rsi
    jb .s
.no:
    xor eax, eax
    ret
.yes:
    mov eax, 1
    ret

; lms_parse -> eax = models listed (into g_models, best first, with g_mscore / g_mctx), -1 when the response is not
; LM Studio's listing. Score: 4 loaded, 2 tool use, 1 context >= 8192; embedding models are left out.
lms_parse:
    push rbx
    push rbp
    push r12
    push r13
    push r14
    push r15
    sub rsp, 8
    lea rdi, [rel g_resp]
    mov rsi, [rel g_rn]
    add rsi, rdi
    lea rdx, [rel k_data]
    call js_key
    test rax, rax
    jz .not
    cmp byte [rax], '['
    jne .not
    mov r12, rax
    mov rdi, rax
    call js_skip
    mov r13, rax                        ; array end
    xor r14d, r14d                      ; models kept
    lea r15, [rel g_mtmp]               ; their ids, NUL-separated
.obj:
    inc r12
    cmp r12, r13
    jae .sort
    cmp byte [r12], '{'
    jne .obj
    mov rdi, r12
    call js_skip
    mov rbx, rax                        ; object end
    mov rdi, r12
    mov rsi, rbx
    lea rdx, [rel k_state]
    call js_key
    test rax, rax
    jz .not                             ; no "state": another server's format
    xor ebp, ebp                        ; score
    mov rdi, rax
    lea rsi, [rel v_loaded]
    call str_pfx
    test eax, eax
    jz .t
    or ebp, 4
.t:
    mov rdi, r12
    mov rsi, rbx
    lea rdx, [rel k_type]
    lea rcx, [rel g_mtype]
    mov r8d, 32
    call in_str
    lea rdi, [rel g_mtype]
    lea rsi, [rel s_embeddings]
    call str_eq
    test eax, eax
    jnz .skip
    cmp r14d, MODELS_N
    jae .skip
    mov rdi, r12
    mov rsi, rbx
    lea rdx, [rel s_tool_use_q]
    call mem_find
    test eax, eax
    jz .ctx
    or ebp, 2
.ctx:
    mov rdi, r12
    mov rsi, rbx
    lea rdx, [rel k_lctx]
    call js_key
    test rax, rax
    jnz .cn
    mov rdi, r12
    mov rsi, rbx
    lea rdx, [rel k_mctx]
    call js_key
    test rax, rax
    jz .cz
.cn:
    call js_uint
    jmp .cs
.cz:
    xor eax, eax
.cs:
    lea rcx, [rel g_mtctx]
    mov [rcx + r14*4], eax
    cmp eax, 8192
    jb .id
    or ebp, 1
.id:
    lea rcx, [rel g_mtscore]
    mov [rcx + r14], bpl
    mov rdi, r12
    mov rsi, rbx
    lea rdx, [rel k_id]
    lea rcx, [rel g_tq]
    mov r8d, NAME_MAX - 2
    call in_str
    test eax, eax
    jz .skip
    lea rcx, [rel g_mtmp + MODELS_MAX - NAME_MAX]
    cmp r15, rcx
    jae .skip
    mov rdi, r15
    lea rsi, [rel g_tq]
    call str_cat
    lea r15, [rax + 1]
    inc r14d
.skip:
    mov r12, rbx
    dec r12
    jmp .obj
.sort:                                  ; best score first, listing order kept within a score
    mov byte [r15], 0
    lea rbx, [rel g_models]
    xor r15d, r15d                      ; models written
    mov ebp, 7
.score:
    xor r12d, r12d
.each:
    cmp r12d, r14d
    jae .lower
    lea rcx, [rel g_mtscore]
    movzx eax, byte [rcx + r12]
    cmp eax, ebp
    jne .enext
    lea rcx, [rel g_mscore]
    mov [rcx + r15], al
    lea rcx, [rel g_mtctx]
    mov eax, [rcx + r12*4]
    lea rcx, [rel g_mctx]
    mov [rcx + r15*4], eax
    lea rdi, [rel g_mtmp]
    mov esi, r12d
    call nth
    mov rsi, rax
    mov rdi, rbx
    call str_cat
    lea rbx, [rax + 1]
    inc r15d
.enext:
    inc r12d
    jmp .each
.lower:
    dec ebp
    jns .score
    mov byte [rbx], 0
    mov [rel g_nmodels], r14d
    mov byte [rel g_mlms], 1
    mov eax, r14d
    jmp .ret
.not:
    mov eax, -1
.ret:
    add rsp, 8
    pop r15
    pop r14
    pop r13
    pop r12
    pop rbp
    pop rbx
    ret

; model_index -> eax = g_model's place in g_models, -1 when not listed
model_index:
    push rbx
    push r12
    sub rsp, 8
    lea rbx, [rel g_models]
    xor r12d, r12d
.m:
    cmp byte [rbx], 0
    je .no
    mov rdi, rbx
    lea rsi, [rel g_model]
    call str_eq
    test eax, eax
    jnz .yes
    mov rdi, rbx
    call str_end
    lea rbx, [rax + 1]
    inc r12d
    jmp .m
.yes:
    mov eax, r12d
    jmp .ret
.no:
    mov eax, -1
.ret:
    add rsp, 8
    pop r12
    pop rbx
    ret

; m_info: " (loaded, tool use, context N)" for the current model when LM Studio described it
m_info:
    cmp byte [rel g_mlms], 0
    je .r0
    push rbx
    call model_index
    test eax, eax
    js .ret
    mov ebx, eax
    lea rdi, [rel s_m_i1]
    call out_str
    lea rcx, [rel g_mscore]
    lea rdi, [rel s_m_loaded]
    lea rax, [rel s_m_notld]
    test byte [rcx + rbx], 4
    cmovz rdi, rax
    call out_str
    lea rcx, [rel g_mscore]
    lea rdi, [rel s_m_tool]
    lea rax, [rel s_m_notool]
    test byte [rcx + rbx], 2
    cmovz rdi, rax
    call out_str
    lea rcx, [rel g_mctx]
    cmp dword [rcx + rbx*4], 0
    je .close
    lea rdi, [rel s_m_ctx]
    call out_str
    lea rcx, [rel g_mctx]
    mov edi, [rcx + rbx*4]
    call out_u32
.close:
    lea rdi, [rel s_m_i2]
    call out_str
.ret:
    pop rbx
.r0:
    ret

; ---------------------------------------------------------------- harness checks of an answer

; claim_check(rdi = question, esi = length): after the LLM's final text (g_txt) - interaction rows among the drugs of
; question + answer, ICD-10-CM codes outside the dictionary, tooth numbers that are not FDI
claim_check:
    push rbx
    push rbp
    push r12
    push r13
    push r14
    push r15
    sub rsp, 8
    xor edx, edx
    call di_norm
    lea rdi, [rel g_txt]
    mov rsi, [rel g_txtlen]
    mov edx, 1
    call di_norm
    lea rdi, [rel s_chk_di]
    call di_pairs
    mov dword [rel g_cklist], 0
    mov dword [rel g_tklist], 0
    mov dword [rel g_txlist], 0
    lea rbx, [rel g_txt]
    xor r12d, r12d                      ; position
.scan:
    movzx eax, byte [rbx + r12]
    test eax, eax
    jz .report
    test r12d, r12d                     ; a word start?
    jz .ws
    movzx ecx, byte [rbx + r12 - 1]
    lea edx, [rcx - '0']
    cmp edx, 9
    jbe .next
    or ecx, 0x20
    sub ecx, 'a'
    cmp ecx, 25
    jbe .next
.ws:
    lea ecx, [rax - 'A']                ; ICD-10-CM: capital, 2 digits, then '.' + code or the K chapter's 3
    cmp ecx, 25
    ja .tooth
    movzx ecx, byte [rbx + r12 + 1]
    sub ecx, '0'
    cmp ecx, 9
    ja .tooth
    movzx ecx, byte [rbx + r12 + 2]
    sub ecx, '0'
    cmp ecx, 9
    ja .tooth
    movzx ecx, byte [rbx + r12 + 3]
    cmp ecx, '.'
    je .dotted
    lea edx, [rcx - '0']                ; a 4th digit: not ICD-10 (CDT D0140 & co)
    cmp edx, 9
    jbe .next
    or ecx, 0x20
    sub ecx, 'a'
    cmp ecx, 25
    jbe .next
    cmp eax, 'K'
    jne .next
    mov r13d, 3
    jmp .code
.dotted:
    mov r13d, 4                         ; length: letter, 2 digits, '.', then letters / digits
    lea r8, [rbx + r12]
.dl:
    movzx ecx, byte [r8 + r13]
    lea edx, [rcx - '0']
    cmp edx, 9
    jbe .dn
    lea edx, [rcx - 'A']
    cmp edx, 25
    ja .dend
.dn:
    inc r13d
    cmp r13d, 9
    jb .dl
.dend:
    cmp r13d, 4
    jbe .next                           ; "K04." alone
.code:
    lea rdi, [rbx + r12]                ; known when a dictionary code starts with it
    mov esi, r13d
    call code_known
    test eax, eax
    jnz .skipw
    lea rdi, [rel g_cklist]
    lea rsi, [rbx + r12]
    mov edx, r13d
    call lst_add
.skipw:
    add r12d, r13d
    jmp .scan
.tooth:                                 ; "tooth N" / "teeth N" / "FDI N" / "#N", and lists after them
    cmp eax, '#'
    je .hash
    lea rdi, [rbx + r12]
    mov esi, 3
    lea rdx, [rel s_w_fdi]
    call ieq
    test eax, eax
    jz .tw
    lea r13d, [r12 + 3]
    jmp .blank
.tw:
    lea rdi, [rbx + r12]
    mov esi, 5
    lea rdx, [rel s_w_tooth]
    call ieq
    test eax, eax
    jnz .word
    lea rdi, [rbx + r12]
    mov esi, 5
    lea rdx, [rel s_w_teeth]
    call ieq
    test eax, eax
    jz .next
.word:
    lea r13d, [r12 + 5]
.blank:
    cmp byte [rbx + r13], ' '
    jne .num
    inc r13d
    jmp .blank
.hash:
    lea r13d, [r12 + 1]
.num:
    xor r14d, r14d                      ; value
    xor r15d, r15d                      ; digits
    lea r8, [rbx + r13]
.nd:
    movzx eax, byte [r8 + r15]
    sub eax, '0'
    cmp eax, 9
    ja .ndone
    imul r14d, r14d, 10
    add r14d, eax
    inc r15d
    cmp r15d, 3
    jb .nd
.ndone:
    test r15d, r15d
    jz .next
    cmp r15d, 2
    ja .next
    movzx eax, byte [r8 + r15]          ; not "10 mm" style numbers: a digit run followed by a letter is no tooth
    or eax, 0x20
    sub eax, 'a'
    cmp eax, 25
    jbe .next
    mov edi, r14d
    call fdi_index
    test eax, eax
    js .notfdi
    mov rcx, [rel g_tallow]             ; an FDI tooth: given by the question or a harness result?
    bt rcx, rax
    jc .more
    lea rdi, [rel g_txlist]
    jmp .add
.notfdi:
    lea rdi, [rel g_tklist]
.add:
    lea rsi, [rbx + r13]
    mov edx, r15d
    call lst_add
.more:                                  ; "36, 37 and 46": the next number of the list
    add r13d, r15d
    cmp byte [rbx + r13], ','
    jne .mb
    inc r13d
.mb:
    cmp byte [rbx + r13], ' '
    jne .mw
    inc r13d
    jmp .mb
.mw:
    lea rdi, [rbx + r13]
    mov esi, 3
    lea rdx, [rel s_w_and]
    call ieq
    mov ecx, 4
    test eax, eax
    jnz .mskip
    lea rdi, [rbx + r13]
    mov esi, 2
    lea rdx, [rel s_w_or]
    call ieq
    mov ecx, 3
    test eax, eax
    jz .mnum
.mskip:
    add r13d, ecx
    cmp byte [rbx + r13 - 1], ' '
    jne .next
    jmp .mb
.mnum:
    movzx eax, byte [rbx + r13]
    sub eax, '0'
    cmp eax, 9
    jbe .num
.next:
    inc r12d
    jmp .scan
.report:
    cmp dword [rel g_cklist], 0
    je .teeth
    lea rdi, [rel s_chk_codes]
    lea rsi, [rel g_cklist]
    call a_list_line
.teeth:
    cmp dword [rel g_tklist], 0
    je .given
    lea rdi, [rel s_chk_teeth]
    lea rsi, [rel g_tklist]
    call a_list_line
.given:
    cmp dword [rel g_txlist], 0
    je .ret
    lea rdi, [rel s_chk_given]
    lea rsi, [rel g_txlist]
    call a_list_line
.ret:
    add rsp, 8
    pop r15
    pop r14
    pop r13
    pop r12
    pop rbp
    pop rbx
    ret

; q_teeth(rdi = text, esi = length) -> rax = the FDI teeth it names, as g_tt bits (0 when none)
q_teeth:
    sub rsp, 8
    call q_norm
    call q_parse
    xor eax, eax
    test byte [rel g_qf], QF_TW | QF_TN
    jz .r
    mov rax, [rel g_tt]
    cmp rax, -1
    jne .r
    xor eax, eax
.r:
    add rsp, 8
    ret

; rf_check(rdi = question, esi = length): the red-flag words it contains, and the SDCEP rule they call for
rf_check:
    push rbx
    push r12
    sub rsp, 8
    xor edx, edx
    call di_norm                        ; g_dq = " words " in lower case
    mov dword [rel g_rflist], 0
    lea rbx, [rel rf_words]
.w:
    cmp byte [rbx], 0
    je .done
    lea rdi, [rel g_dq]
    mov rsi, rbx
    call str_find
    test rax, rax
    jz .nx
    mov rdi, rbx
    call str_len
    lea edx, [rax - 2]                  ; without the blanks around it
    lea rsi, [rbx + 1]
    lea rdi, [rel g_rflist]
    call lst_add
.nx:
    mov rdi, rbx
    call zskip
    mov rbx, rax
    jmp .w
.done:
    cmp dword [rel g_rflist], 0
    je .ret
    lea rdi, [rel s_rf_hdr]
    lea rsi, [rel g_rflist]
    call a_list_line
    lea rdi, [rel s_rf_act]
    call a_text
.ret:
    add rsp, 8
    pop r12
    pop rbx
    ret

; code_known(rdi = code text, esi = length) -> eax = 1 when some dictionary code starts with it
code_known:
    push rbx
    lea rbx, [rel path_lut]
    xor r8d, r8d
.row:
    cmp r8d, 32
    jae .no
    xor ecx, ecx
.c:
    cmp ecx, esi
    je .yes
    mov al, [rdi + rcx]
    cmp al, [rbx + rcx]
    jne .nx
    inc ecx
    jmp .c
.nx:
    add rbx, PATHO_STRIDE
    inc r8d
    jmp .row
.yes:
    mov eax, 1
    pop rbx
    ret
.no:
    xor eax, eax
    pop rbx
    ret

; ---------------------------------------------------------------- settings and the TUI commands

; llm_init: once - built-in default, then the settings file, then DENT_LLM_URL / DENT_LLM_MODEL
llm_init:
    cmp byte [rel g_llm_init], 0
    jne .ret
    push rbx
    mov byte [rel g_llm_init], 1
    lea rdi, [rel g_url]
    lea rsi, [rel s_def_url]
    call str_cat
    lea rdi, [rel g_model]
    lea rsi, [rel s_def_model]
    call str_cat
    lea rdi, [rel s_env_cfg]            ; settings file: $DENT_LLM_CONFIG, else beside the weights
    lea rsi, [rel g_cfgpath]
    mov edx, EXE_PATH_MAX
    call os_getenv
    test rax, rax
    jnz .load
    lea rdi, [rel s_cfg_name]
    lea rsi, [rel g_cfgpath]
    call exe_sibling
    test eax, eax
    jnz .load
    lea rdi, [rel g_cfgpath]
    lea rsi, [rel s_cfg_name]
    call str_cat
.load:
    call cfg_load
    lea rdi, [rel s_env_url]
    lea rsi, [rel g_url]
    call env_over
    lea rdi, [rel s_env_model]
    lea rsi, [rel g_model]
    call env_over
    call url_fmt
    pop rbx
.ret:
    ret

; env_over(rdi = variable, rsi = setting): the variable replaces the setting when set
env_over:
    push rbx
    mov rbx, rsi
    lea rsi, [rel g_tq]
    mov edx, 256
    call os_getenv
    test rax, rax
    jz .ret
    mov rdi, rbx
    lea rsi, [rel g_tq]
    call str_cat
.ret:
    pop rbx
    ret

; url_fmt: g_fmt from g_url
url_fmt:
    lea rdi, [rel g_url]
    lea rsi, [rel s_cc]
    call str_find
    test rax, rax
    setnz byte [rel g_fmt]
    mov byte [rel g_local], 1           ; loopback servers (llama.cpp, Ollama, LM Studio, vLLM)
    lea rdi, [rel g_url]
    lea rsi, [rel s_loc1]
    call str_find
    test rax, rax
    jnz .ret
    lea rdi, [rel g_url]
    lea rsi, [rel s_loc2]
    call str_find
    test rax, rax
    jnz .ret
    lea rdi, [rel g_url]
    lea rsi, [rel s_loc3]
    call str_find
    test rax, rax
    jnz .ret
    mov byte [rel g_local], 0
.ret:
    ret

; str_find(rdi = text, rsi = NUL-terminated needle) -> rax = first occurrence, 0 if none
str_find:
    push rbx
    mov rbx, rdi
.s:
    cmp byte [rbx], 0
    je .no
    mov rdi, rbx
    push rsi
    call str_pfx
    pop rsi
    test eax, eax
    jnz .yes
    inc rbx
    jmp .s
.yes:
    mov rax, rbx
    pop rbx
    ret
.no:
    xor eax, eax
    pop rbx
    ret

; cfg_load: llm=on|off, url=, model= lines of the settings file (missing file: nothing changes)
cfg_load:
    push rbx
    push r12
    push r13
    OS_MMAP_RO g_cfgpath
    test rax, rax
    jz .ret
    mov rbx, rax
    mov r12, rax
    lea r13, [rax + rdx]
.line:
    cmp r12, r13
    jae .done
    mov rdi, r12
    lea rsi, [rel s_c_on]
    call str_pfx_n
    jz .url
    mov byte [rel g_cfg_on], 1
.url:
    mov rdi, r12
    lea rsi, [rel s_c_url]
    call str_pfx_n
    jz .model
    lea rdi, [r12 + 4]
    lea rsi, [rel g_url]
    mov edx, ENV_MAX - 1
    call cfg_val
.model:
    mov rdi, r12
    lea rsi, [rel s_c_model]
    call str_pfx_n
    jz .eol
    lea rdi, [r12 + 6]
    lea rsi, [rel g_model]
    mov edx, 255
    call cfg_val
.eol:
    cmp r12, r13
    jae .done
    cmp byte [r12], 10
    je .nl
    inc r12
    jmp .eol
.nl:
    inc r12
    jmp .line
.done:
    sub r13, rbx
    mov rdi, rbx
    mov rsi, r13
    call os_unmap
.ret:
    pop r13
    pop r12
    pop rbx
    ret

; str_pfx_n(rdi, rsi = prefix) -> ZF clear (jnz) when rdi starts with it (rdi, rsi kept)
str_pfx_n:
    push rdi
    push rsi
    call str_pfx
    pop rsi
    pop rdi
    test eax, eax
    ret

; cfg_val(rdi = value up to CR / LF / end of file (r13), rsi = setting, edx = room): copy it
cfg_val:
    xor ecx, ecx
.c:
    lea rax, [rdi + rcx]
    cmp rax, r13
    jae .end
    movzx eax, byte [rdi + rcx]
    cmp eax, ' '
    jb .end
    cmp ecx, edx
    jae .end
    mov [rsi + rcx], al
    inc ecx
    jmp .c
.end:
    mov byte [rsi + rcx], 0
    ret

; cfg_save: write the settings file (never the key)
cfg_save:
    push rbx
    lea rdi, [rel g_cfgbuf]
    lea rsi, [rel s_c_on]
    cmp byte [rel g_brain], 0
    jne .on
    lea rsi, [rel s_c_off]
.on:
    call str_cat
    mov byte [rax], 10
    lea rdi, [rax + 1]
    lea rsi, [rel s_c_url]
    call str_cat
    mov rdi, rax
    lea rsi, [rel g_url]
    call str_cat
    mov byte [rax], 10
    lea rdi, [rax + 1]
    lea rsi, [rel s_c_model]
    call str_cat
    mov rdi, rax
    lea rsi, [rel g_model]
    call str_cat
    mov byte [rax], 10
    lea rdx, [rax + 1]
    lea rsi, [rel g_cfgbuf]
    sub rdx, rsi
    lea rdi, [rel g_cfgpath]
    call os_write_file
    pop rbx
    ret

; llm_tui_start: the TUI's first lines about the LLM (the settings file's llm=on turns it on)
llm_tui_start:
    sub rsp, 8
    call llm_init
    cmp byte [rel g_cfg_on], 0
    je .chk
    mov byte [rel g_brain], 1
.chk:
    cmp byte [rel g_brain], 0
    je .hint
    mov qword [rel g_opos], 0
    lea rdi, [rel s_m_on]
    call out_str
    lea rdi, [rel u_dot]
    call out_str
    call m_model
    lea rdi, [rel u_dot]
    call out_str
    lea rdi, [rel g_url]
    call out_str
    lea rdi, [rel s_m_start]
    call out_str
    mov edi, 'S'
    call tr_ingest
    cmp byte [rel g_local], 0
    je .ret
    call models_fetch                   ; a loopback server: is the saved model a usable one?
    cmp byte [rel g_mlms], 0
    je .ret
    cmp dword [rel g_nmodels], 0
    je .ret
    test byte [rel g_mscore], 2         ; the best listed model has tool use ...
    jz .ret
    call model_index
    test eax, eax
    js .switch                          ; ... and the saved one is not listed or has none
    lea rcx, [rel g_mscore]
    test byte [rcx + rax], 2
    jnz .ret
.switch:
    mov qword [rel g_opos], 0
    lea rdi, [rel s_m_sw1]
    call out_str
    call m_model
    lea rdi, [rel s_m_sw2]
    call out_str
    lea rdi, [rel g_model]
    lea rsi, [rel g_models]
    call str_cat
    call m_model
    call m_info
    lea rdi, [rel s_m_sw3]
    call out_str
    mov edi, 'W'
    call tr_ingest
    call cfg_save
    jmp .ret
.hint:
    lea rsi, [rel s_m_hint]
    mov edi, 'H'
    call tr_put
.ret:
    add rsp, 8
    ret

; m_model: the model, or how to pick one
m_model:
    lea rdi, [rel g_model]
    cmp byte [rdi], 0
    jne out_str
    lea rdi, [rel s_m_nomodel]
    jmp out_str

; cmd_model(rdi = argument, esi = length): /model [preset | URL | model id | off], then the status with the
; server's model list
cmd_model:
    push rbx
    push r12
    push r13
    mov rbx, rdi
    mov r12d, esi
    xor r13d, r13d                      ; 1: take the first model the server lists
    call llm_init
    test r12d, r12d
    jz .status
    cmp r12d, ENV_MAX - 1
    jb .copy
    mov r12d, ENV_MAX - 1
.copy:
    lea rdi, [rel g_tq]
    mov rsi, rbx
    mov ecx, r12d
    rep movsb
    mov byte [rdi], 0
    lea rdi, [rel g_tq]
    lea rsi, [rel s_off]
    call str_eq
    test eax, eax
    jz .preset
    mov byte [rel g_brain], 0
    call cfg_save
    jmp .show
.preset:
    lea rbx, [rel presets]
.p:
    lea rax, [rel presets_end]
    cmp rbx, rax
    jae .url
    lea rdi, [rel g_tq]
    mov rsi, rbx
    call str_eq
    test eax, eax
    jnz .use
    add rbx, 112
    jmp .p
.use:
    lea rdi, [rel g_url]
    lea rsi, [rbx + 16]
    call str_cat
    mov byte [rel g_model], 0
    cmp byte [rbx + 80], '*'
    sete r13b
    je .on
    lea rdi, [rel g_model]
    lea rsi, [rbx + 80]
    call str_cat
    jmp .on
.url:
    lea rdi, [rel g_tq]
    lea rsi, [rel s_http]
    call str_pfx_n
    jnz .seturl
    lea rsi, [rel s_https]
    call str_pfx_n
    jz .setmodel
.seturl:
    lea rdi, [rel g_url]
    lea rsi, [rel g_tq]
    call str_cat
    jmp .on
.setmodel:
    lea rdi, [rel g_model]
    lea rsi, [rel g_tq]
    mov byte [rsi + 255], 0
    call str_cat
.on:
    call url_fmt
    mov byte [rel g_brain], 1
.status:
    call models_fetch
    mov ebx, eax
    test r12d, r12d                     ; a change, and the server lists models: keep the model only if
    jz .save                            ; listed (an empty one too unless the preset says "*")
    test ebx, ebx
    jle .save
    cmp byte [rel g_model], 0
    jne .listed
    test r13d, r13d
    jz .save
    jmp .first
.listed:
    call model_listed
    test eax, eax
    jnz .save
.first:
    lea rdi, [rel g_model]
    lea rsi, [rel g_models]
    call str_cat
.save:
    test r12d, r12d
    jz .show_list
    call cfg_save
.show_list:
    mov qword [rel g_opos], 0
    lea rdi, [rel s_m_on]
    cmp byte [rel g_brain], 0
    jne .l1
    lea rdi, [rel s_m_off_t]
.l1:
    call out_str
    lea rdi, [rel u_dot]
    call out_str
    call m_model
    call m_info
    lea rdi, [rel u_dot]
    call out_str
    lea rdi, [rel g_url]
    call out_str
    mov edi, 10
    call out_chr
    lea rdi, [rel s_m_fa]               ; format and key source
    cmp byte [rel g_fmt], 0
    je .f
    lea rdi, [rel s_m_fo]
.f:
    call out_str
    lea rdi, [rel s_m_key]
    call out_str
    call key_resolve
    lea rdi, [rel s_m_k0]
    test eax, eax
    jz .k
    lea rdi, [rel s_m_k1]
    cmp eax, 1
    je .k
    lea rdi, [rel s_m_k2a]
    cmp byte [rel g_fmt], 0
    je .k
    lea rdi, [rel s_m_k2o]
.k:
    call out_str
    mov edi, 10
    call out_chr
    test ebx, ebx                       ; the server's answer
    js .err
    lea rdi, [rel s_m_n1]
    call out_str
    mov edi, ebx
    call out_u32
    lea rdi, [rel s_m_n2]
    call out_str
    jmp .l3
.err:
    lea rdi, [rel s_m_unreach]
    cmp ebx, -1
    je .e1
    lea rdi, [rel s_m_nolist]
    call out_str
    call out_resp
    jmp .l3
.e1:
    call out_str
.l3:
    mov edi, 10
    call out_chr
    lea rdi, [rel s_m_go]
    cmp byte [rel g_brain], 0
    jne .l4
    lea rdi, [rel s_m_stop]
.l4:
    call out_str
    mov edi, 10
    call out_chr
    lea rdi, [rel s_m_saved]
    call out_str
    lea rdi, [rel g_cfgpath]
    call out_str
    mov edi, 'S'
    call tr_ingest
    jmp .ret
.show:                                  ; /model off
    mov qword [rel g_opos], 0
    lea rdi, [rel s_m_off_t]
    call out_str
    lea rdi, [rel u_dot]
    call out_str
    lea rdi, [rel s_m_stop]
    call out_str
    mov edi, 'S'
    call tr_ingest
.ret:
    pop r13
    pop r12
    pop rbx
    ret

; cmd_key(rdi = argument, esi = length): /key - the API key for this session (printable ASCII kept), none = clear
cmd_key:
    sub rsp, 8
.b:
    test esi, esi
    jz .clear
    cmp byte [rdi], ' '
    jne .copy
    inc rdi
    dec esi
    jmp .b
.copy:
    lea rdx, [rel g_ukey]
    xor ecx, ecx
.c:
    cmp ecx, esi
    jae .end
    cmp ecx, 500
    jae .end
    movzx eax, byte [rdi + rcx]
    inc ecx
    cmp eax, '!'
    jb .c
    cmp eax, '~'
    ja .c
    mov [rdx], al
    inc rdx
    jmp .c
.end:
    mov byte [rdx], 0
    lea rsi, [rel s_k_set]
    mov edi, 'S'
    call tr_put
    jmp .ret
.clear:
    mov byte [rel g_ukey], 0
    lea rsi, [rel s_k_clr]
    mov edi, 'S'
    call tr_put
.ret:
    add rsp, 8
    ret

; model_listed -> eax = 1 when g_model is one of g_models
model_listed:
    push rbx
    lea rbx, [rel g_models]
.m:
    cmp byte [rbx], 0
    je .no
    mov rdi, rbx
    lea rsi, [rel g_model]
    call str_eq
    test eax, eax
    jnz .ret
    mov rdi, rbx
    call str_end
    lea rbx, [rax + 1]
    jmp .m
.no:
    xor eax, eax
.ret:
    pop rbx
    ret

; menu_models(edi = where the typed argument starts): /model's completion menu - off, the presets and the models
; the server listed at the last /model
menu_models:
    push rbx
    mov [rel g_mword], edi
    mov dword [rel g_mdirn], 0
    lea rax, [rel g_line]
    add rax, rdi
    mov [rel g_mpre], rax
    mov eax, [rel g_cur]
    sub eax, edi
    mov [rel g_mpren], eax
    mov dword [rel g_mn], 0
    lea rdi, [rel s_off]
    xor esi, esi
    call menu_add
    lea rbx, [rel presets]
.p:
    lea rax, [rel presets_end]
    cmp rbx, rax
    jae .models
    mov rdi, rbx
    xor esi, esi
    call menu_add
    add rbx, 112
    jmp .p
.models:
    lea rbx, [rel g_models]
.m:
    cmp byte [rbx], 0
    je .show
    mov rdi, rbx
    xor esi, esi
    call menu_add
    mov rdi, rbx
    call str_end
    lea rbx, [rax + 1]
    jmp .m
.show:
    mov edi, 2
    call menu_show
    pop rbx
    ret

; models_fetch -> eax = models listed (into g_models), -1 server unreachable, -2 no list in its answer
models_fetch:
    push rbx
    push r12
    push r13
    mov byte [rel g_models], 0
    mov dword [rel g_nmodels], 0
    mov byte [rel g_mlms], 0
    call net_lib
    test eax, eax
    jnz .unreach
    call hdr_build
    cmp byte [rel g_tui], 0
    je .lms
    lea rdi, [rel s_busy_models]
    call tui_busy
.lms:
    lea rdi, [rel g_murl]               ; LM Studio's own listing (state, type, tool use, context) when the URL
    lea rsi, [rel g_url]                ; has /v1/: http://host:port/api/v0/models
    call str_cat
    lea rdi, [rel g_murl]
    lea rsi, [rel s_v1]
    call str_find
    test rax, rax
    jz .generic
    mov rdi, rax
    lea rsi, [rel s_lms_models]
    call str_cat
    lea rdi, [rel g_murl]
    mov esi, 1
    call net_req
    test rax, rax
    js .unreach
    call lms_parse
    test eax, eax
    jns .ret
.generic:
    lea rdi, [rel g_murl]               ; .../chat/completions or .../messages -> .../models
    lea rsi, [rel g_url]
    call str_cat
    lea rdi, [rel g_murl]
    lea rsi, [rel s_cc]
    call str_find
    test rax, rax
    jnz .cut
    lea rdi, [rel g_murl]
    lea rsi, [rel s_msgs]
    call str_find
    test rax, rax
    jz .nolist
.cut:
    mov rdi, rax
    lea rsi, [rel s_models]
    call str_cat
    lea rdi, [rel g_murl]
    mov esi, 1
    call net_req
    test rax, rax
    js .unreach
    lea rdi, [rel g_resp]
    lea rsi, [rdi + rax]
    mov r13, rsi
    lea rdx, [rel k_data]
    call js_key
    test rax, rax
    jz .nolist
    cmp byte [rax], '['
    jne .nolist
    mov r12, rax                        ; array start
    mov rdi, rax
    call js_skip
    mov r13, rax                        ; array end
    lea rbx, [rel g_models]
.find:
    cmp dword [rel g_nmodels], MODELS_N
    jae .end
.obj:
    inc r12
    cmp r12, r13
    jae .end
    cmp byte [r12], '{'
    jne .obj
    mov rdi, r12
    call js_skip
    mov [rel g_oend], rax
    mov rdi, r12
    mov rsi, rax
    lea rdx, [rel k_id]
    lea rcx, [rel g_tq]
    mov r8d, NAME_MAX - 2
    call in_str
    mov r12, [rel g_oend]
    dec r12                             ; .obj steps past it
    test eax, eax
    jz .find
    lea rdi, [rel g_tq]                 ; embedding models answer no chat
    lea rsi, [rel s_embed]
    call str_find
    test rax, rax
    jnz .find
    lea rcx, [rel g_models + MODELS_MAX - NAME_MAX]
    cmp rbx, rcx
    jae .end
    mov rdi, rbx
    lea rsi, [rel g_tq]
    call str_cat
    lea rbx, [rax + 1]
    mov byte [rbx], 0
    inc dword [rel g_nmodels]
    jmp .find
.end:
    mov eax, [rel g_nmodels]
    jmp .ret
.unreach:
    mov eax, -1
    jmp .ret
.nolist:
    mov eax, -2
.ret:
    mov qword [rel g_busy], 0
    pop r13
    pop r12
    pop rbx
    ret

; key_resolve -> eax = 0 no key, 1 /key, 2 environment; g_key = the key
key_resolve:
    sub rsp, 8
    mov byte [rel g_key], 0
    cmp byte [rel g_ukey], 0
    je .env
    lea rdi, [rel g_key]
    lea rsi, [rel g_ukey]
    call str_cat
    mov eax, 1
    jmp .ret
.env:
    lea rdi, [rel s_env_akey]
    cmp byte [rel g_fmt], 0
    je .get
    lea rdi, [rel s_env_okey]
.get:
    lea rsi, [rel g_key]
    mov edx, 512
    call os_getenv
    xor ecx, ecx
    test rax, rax
    setnz cl
    lea eax, [rcx + rcx]
.ret:
    add rsp, 8
    ret

; hdr_build: g_hdr = the request headers for the active format and key ("\r\n" after each)
hdr_build:
    sub rsp, 8
    call key_resolve
    lea rdi, [rel g_hdr]
    lea rsi, [rel s_hdr_ct]
    call str_cat
    cmp byte [rel g_fmt], 0
    jne .o
    mov rdi, rax
    lea rsi, [rel s_hdr_a]
    call str_cat
    cmp byte [rel g_key], 0
    je .ret
    mov rdi, rax
    lea rsi, [rel s_hdr_xkey]
    call str_cat
    jmp .key
.o:
    cmp byte [rel g_key], 0
    je .ret
    mov rdi, rax
    lea rsi, [rel s_hdr_bearer]
    call str_cat
.key:
    mov rdi, rax
    lea rsi, [rel g_key]
    call str_cat
    mov rdi, rax
    lea rsi, [rel s_crlf]
    call str_cat
.ret:
    add rsp, 8
    ret

; ---------------------------------------------------------------- JSON (well-formed server output assumed;
; every scan also stops at the NUL after the response)

; ws_skip(rax) -> rax at the next non-blank
ws_skip:
    cmp byte [rax], ' '
    je .s
    cmp byte [rax], 9
    je .s
    cmp byte [rax], 10
    je .s
    cmp byte [rax], 13
    jne .r
.s:
    inc rax
    jmp ws_skip
.r:
    ret

; js_key_in(rdi = object or 0, rsi = its end, rdx = key) -> rax = js_key, 0 without an object
js_key_in:
    xor eax, eax
    test rdi, rdi
    jnz js_key
    ret

; js_key(rdi = start, rsi = end, rdx = '"key"') -> rax = its value (blanks skipped), 0 if absent. A string value
; equal to the key is never followed by ':', and keys inside string values have escaped quotes, so neither matches.
js_key:
    mov r8, rdx
    xor ecx, ecx
.kl:
    cmp byte [r8 + rcx], 0
    je .scan0
    inc ecx
    jmp .kl
.scan0:
    sub rsi, rcx
.scan:
    cmp rdi, rsi
    ja .no
    xor edx, edx
.cmp:
    cmp edx, ecx
    je .hit
    mov al, [rdi + rdx]
    cmp al, [r8 + rdx]
    jne .adv
    inc edx
    jmp .cmp
.hit:
    lea rax, [rdi + rcx]
    call ws_skip
    cmp byte [rax], ':'
    jne .adv
    inc rax
    jmp ws_skip
.adv:
    inc rdi
    jmp .scan
.no:
    xor eax, eax
    ret

; js_skip(rdi = value) -> rax = just after it
js_skip:
    movzx eax, byte [rdi]
    cmp al, '"'
    je .str
    cmp al, '{'
    je .nest
    cmp al, '['
    je .nest
.sc:
    movzx eax, byte [rdi]
    cmp al, ' '
    jbe .r                              ; blank, control or NUL
    cmp al, ','
    je .r
    cmp al, '}'
    je .r
    cmp al, ']'
    je .r
    inc rdi
    jmp .sc
.str:
    call js_sskip
.r:
    mov rax, rdi
    ret
.nest:
    xor ecx, ecx
.n:
    movzx eax, byte [rdi]
    test al, al
    jz .r
    cmp al, '"'
    jne .n1
    call js_sskip
    jmp .n
.n1:
    inc rdi
    cmp al, '{'
    je .open
    cmp al, '['
    je .open
    cmp al, '}'
    je .close
    cmp al, ']'
    jne .n
.close:
    dec ecx
    jnz .n
    jmp .r
.open:
    inc ecx
    jmp .n

; js_sskip(rdi = '"') -> rdi after the closing quote (or at the NUL); only eax changes
js_sskip:
    inc rdi
.c:
    movzx eax, byte [rdi]
    test al, al
    jz .e
    inc rdi
    cmp al, '\'
    jne .q
    cmp byte [rdi], 0
    je .e
    inc rdi
    jmp .c
.q:
    cmp al, '"'
    jne .c
.e:
    ret

; js_str(rdi = '"', rsi = out, rdx = capacity) -> rax = bytes written (NUL-terminated): escapes decoded,
; \uXXXX (and surrogate pairs) as UTF-8, control characters other than newline as blanks
js_str:
    push rbx
    mov r8, rsi
    xor eax, eax
    cmp rdx, 8
    jb .end
    lea r9, [rsi + rdx - 5]
    inc rdi
.c:
    cmp rsi, r9
    jae .end
    movzx eax, byte [rdi]
    test eax, eax
    jz .end
    inc rdi
    cmp eax, '"'
    je .end
    cmp eax, '\'
    je .esc
.ctl:
    cmp eax, 10
    je .put
    cmp eax, ' '
    jae .put
    mov eax, ' '
.put:
    mov [rsi], al
    inc rsi
    jmp .c
.esc:
    movzx eax, byte [rdi]
    test eax, eax
    jz .end
    inc rdi
    cmp eax, 'u'
    je .u
    cmp eax, 'n'
    jne .esc2
    mov eax, 10
    jmp .put
.esc2:
    cmp eax, 'a'                        ; \t \r \b \f -> blank; \" \\ \/ -> themselves
    jb .put
    mov eax, ' '
    jmp .put
.u:
    call hex4
    js .put                             ; malformed: keep the 'u'
    cmp eax, 0xD800
    jb .enc
    cmp eax, 0xDC00
    jae .enc
    cmp word [rdi], 'u' << 8 | '\'      ; high surrogate + \uDCxx
    jne .enc
    mov ebx, eax
    lea r10, [rdi - 6]                  ; this \u, when no low surrogate follows
    add rdi, 2
    call hex4
    js .lone
    cmp eax, 0xDC00
    jb .lone
    cmp eax, 0xE000
    jae .lone
    sub ebx, 0xD800
    shl ebx, 10
    lea eax, [rbx + rax - 0xDC00 + 0x10000]
    jmp .enc
.lone:
    lea rdi, [r10 + 6]
    mov eax, 0xFFFD
.enc:
    cmp eax, 0x80
    jb .ctl
    cmp eax, 0x800
    jae .e3
    mov edx, eax
    shr edx, 6
    or dl, 0xC0
    mov [rsi], dl
    and al, 0x3F
    or al, 0x80
    mov [rsi + 1], al
    add rsi, 2
    jmp .c
.e3:
    cmp eax, 0x10000
    jae .e4
    mov edx, eax
    shr edx, 12
    or dl, 0xE0
    mov [rsi], dl
    mov edx, eax
    shr edx, 6
    and dl, 0x3F
    or dl, 0x80
    mov [rsi + 1], dl
    and al, 0x3F
    or al, 0x80
    mov [rsi + 2], al
    add rsi, 3
    jmp .c
.e4:
    mov edx, eax
    shr edx, 18
    or dl, 0xF0
    mov [rsi], dl
    mov edx, eax
    shr edx, 12
    and dl, 0x3F
    or dl, 0x80
    mov [rsi + 1], dl
    mov edx, eax
    shr edx, 6
    and dl, 0x3F
    or dl, 0x80
    mov [rsi + 2], dl
    and al, 0x3F
    or al, 0x80
    mov [rsi + 3], al
    add rsi, 4
    jmp .c
.end:
    mov byte [rsi], 0
    mov rax, rsi
    sub rax, r8
    pop rbx
    ret

; hex4(rdi = 4 hex digits) -> eax = value, rdi advanced; SF set (eax = 'u', rdi kept) when malformed
hex4:
    xor eax, eax
    xor ecx, ecx
.d:
    movzx edx, byte [rdi + rcx]
    or edx, 0x20                        ; lower case (digits keep their value)
    sub edx, '0'
    cmp edx, 9
    jbe .v
    sub edx, 'a' - '0' - 10
    cmp edx, 10
    jb .bad
    cmp edx, 15
    ja .bad
.v:
    shl eax, 4
    or eax, edx
    inc ecx
    cmp ecx, 4
    jb .d
    add rdi, 4
    test eax, eax                       ; SF clear
    ret
.bad:
    mov eax, -1
    test eax, eax
    mov eax, 'u'
    ret

; str_pfx(rdi = text, rsi = NUL-terminated prefix) -> eax = 1 when text starts with it; rdi, rsi advance
str_pfx:
    movzx eax, byte [rsi]
    test eax, eax
    jz .yes
    cmp al, [rdi]
    jne .no
    inc rdi
    inc rsi
    jmp str_pfx
.yes:
    mov eax, 1
    ret
.no:
    xor eax, eax
    ret

; str_cat(rdi = destination, rsi = NUL-terminated source) -> rax = the copied NUL
str_cat:
    mov al, [rsi]
    mov [rdi], al
    test al, al
    jz .r
    inc rdi
    inc rsi
    jmp str_cat
.r:
    mov rax, rdi
    ret

; ---------------------------------------------------------------- request body (overflow sets g_rovf)

; req_byte(al): only rcx, rdx change
req_byte:
    mov rdx, [rel g_rlen]
    cmp rdx, REQ_MAX - 16
    jae .ovf
    lea rcx, [rel g_req]
    mov [rcx + rdx], al
    inc rdx
    mov [rel g_rlen], rdx
    ret
.ovf:
    mov byte [rel g_rovf], 1
    ret

; req_mem(rdi = bytes, rsi = count)
req_mem:
    test rsi, rsi
    jz .r
    mov al, [rdi]
    call req_byte
    inc rdi
    dec rsi
    jmp req_mem
.r:
    ret

; req_str(rdi = NUL-terminated JSON text) -> rdi at its NUL
req_str:
    mov al, [rdi]
    test al, al
    jz .r
    call req_byte
    inc rdi
    jmp req_str
.r:
    ret

; req_esc_str(rdi = NUL-terminated text) / req_esc(rdi = text, rsi = length): as JSON string contents
req_esc_str:
    mov rsi, rdi
.l:
    cmp byte [rsi], 0
    je .go
    inc rsi
    jmp .l
.go:
    sub rsi, rdi
req_esc:
    lea r8, [rdi + rsi]
.c:
    cmp rdi, r8
    jae .r
    movzx eax, byte [rdi]
    inc rdi
    cmp al, '"'
    je .bs
    cmp al, '\'
    je .bs
    cmp al, ' '
    jb .ctl
.put:
    call req_byte
    jmp .c
.bs:
    mov r9d, eax
    mov al, '\'
    call req_byte
    mov eax, r9d
    jmp .put
.ctl:
    cmp al, 10
    jne .u
    mov al, '\'
    call req_byte
    mov al, 'n'
    jmp .put
.u:
    mov r9d, eax
    mov al, '\'
    call req_byte
    mov al, 'u'
    call req_byte
    mov al, '0'
    call req_byte
    call req_byte
    mov eax, r9d
    shr eax, 4
    lea r10, [rel hex_digits]
    mov al, [r10 + rax]
    call req_byte
    mov eax, r9d
    and eax, 15
    mov al, [r10 + rax]
    jmp .put
.r:
    ret

; ---------------------------------------------------------------- transport

; net_lib -> eax = 0 when the HTTP library is bound (tried once)
net_lib:
    movzx eax, byte [rel g_net]
    cmp eax, 1
    je .ok
    test eax, eax
    jnz .fail
    push rbx
    push r12
    push r13
    mov byte [rel g_net], 2
    lea rdi, [rel s_net_lib]
    call os_dlopen
    test rax, rax
    jz .done
    mov rbx, rax
    lea r12, [rel s_net_fns]
    lea r13, [rel g_net_fn]
.sym:
    cmp byte [r12], 0
    je .bound
    mov rdi, rbx
    mov rsi, r12
    call os_dlsym
    test rax, rax
    jz .done
    mov [r13], rax
    add r13, 8
.skip:
    inc r12
    cmp byte [r12 - 1], 0
    jne .skip
    jmp .sym
.bound:
%ifdef WIN64
    CALL_ABI [rel g_net_fn], w_agent, 4, 0, 0, 0        ; WinHttpOpen(agent, AUTOMATIC_PROXY)
    test rax, rax
    jz .done
    mov [rel g_hsess], rax
    mov rbx, rax
    CALL_ABI [rel g_net_fn + 8], rbx, 0, 30000, 60000, 600000   ; resolve, connect, send, receive (ms)
%endif
    mov byte [rel g_net], 1
.done:
    pop r13
    pop r12
    pop rbx
    movzx eax, byte [rel g_net]
    cmp eax, 1
    jne .fail
.ok:
    xor eax, eax
    ret
.fail:
    mov eax, 1
    ret

%ifdef WIN64
; url_parse(rdi = http[s]://host[:port][/path]) -> eax = 0 and g_whost, g_port, g_secure, g_wpath; 1 if malformed
url_parse:
    mov rsi, rdi
    mov dword [rel g_port], 80
    mov byte [rel g_secure], 0
    cmp dword [rsi], 'http'
    jne .bad
    add rsi, 4
    cmp byte [rsi], 's'
    jne .colon
    inc rsi
    mov byte [rel g_secure], 1
    mov dword [rel g_port], 443
.colon:
    cmp byte [rsi], ':'
    jne .bad
    cmp word [rsi + 1], '//'
    jne .bad
    add rsi, 3
    lea rdi, [rel g_whost]
    mov ecx, 255
.host:
    movzx eax, byte [rsi]
    test eax, eax
    jz .hend
    cmp eax, ':'
    je .hend
    cmp eax, '/'
    je .hend
    mov [rdi], ax
    add rdi, 2
    inc rsi
    dec ecx
    jz .bad
    jmp .host
.hend:
    mov word [rdi], 0
    lea rax, [rel g_whost]
    cmp rdi, rax
    je .bad
    cmp byte [rsi], ':'
    jne .path
    inc rsi
    xor eax, eax
.pd:
    movzx ecx, byte [rsi]
    sub ecx, '0'
    cmp ecx, 9
    ja .pe
    imul eax, eax, 10
    add eax, ecx
    inc rsi
    cmp eax, 65535
    ja .bad
    jmp .pd
.pe:
    test eax, eax
    jz .bad
    mov [rel g_port], eax
.path:
    lea rdi, [rel g_wpath]
    cmp byte [rsi], '/'
    je .wide
    mov word [rdi], '/'
    add rdi, 2
.wide:
    call widen
    xor eax, eax
    ret
.bad:
    mov eax, 1
    ret

; widen(rsi = ASCII, rdi = UTF-16 out), NUL included
widen:
    movzx eax, byte [rsi]
    mov [rdi], ax
    add rdi, 2
    inc rsi
    test eax, eax
    jnz widen
    ret
%endif

; net_req(rdi = URL, esi = 1 GET / 0 POST of g_req) -> rax = response bytes in g_resp (NUL-terminated), -1 when
; the server could not be reached. Headers: g_hdr.
net_req:
    push rbx
    push r12
    push r13
    mov qword [rel g_rn], 0
    mov r13, -1
    mov [rel g_get], sil
    mov [rel g_rqurl], rdi
%ifdef WIN64
    call url_parse
    test eax, eax
    jnz .ret
    lea rsi, [rel g_hdr]
    lea rdi, [rel g_whdr]
    call widen
    mov r12d, [rel g_port]
    CALL_ABI [rel g_net_fn + 16], [rel g_hsess], g_whost, r12, 0           ; WinHttpConnect
    test rax, rax
    jz .ret
    mov rbx, rax
    lea rax, [rel w_post]
    lea rcx, [rel w_get]
    cmp byte [rel g_get], 0
    cmovne rax, rcx
    mov [rel g_verb], rax
    movzx r12d, byte [rel g_secure]
    shl r12d, 23                                                            ; WINHTTP_FLAG_SECURE
    CALL_ABI [rel g_net_fn + 24], rbx, [rel g_verb], g_wpath, 0, 0, 0, r12 ; WinHttpOpenRequest
    test rax, rax
    jz .conn
    mov [rel g_hreq], rax
    cmp byte [rel g_get], 0
    jne .sget
    mov r12, [rel g_rlen]
    CALL_ABI [rel g_net_fn + 32], [rel g_hreq], g_whdr, -1, g_req, r12, r12, 0   ; WinHttpSendRequest
    jmp .sent
.sget:
    CALL_ABI [rel g_net_fn + 32], [rel g_hreq], g_whdr, -1, 0, 0, 0, 0
.sent:
    test eax, eax
    jz .req
    CALL_ABI [rel g_net_fn + 40], [rel g_hreq], 0                          ; WinHttpReceiveResponse
    test eax, eax
    jz .req
.read:
    mov r12d, RESP_MAX - 1
    sub r12, [rel g_rn]
    jz .got
    lea rax, [rel g_resp]
    add rax, [rel g_rn]
    CALL_ABI [rel g_net_fn + 48], [rel g_hreq], rax, r12, g_nread          ; WinHttpReadData
    test eax, eax
    jz .got
    mov eax, [rel g_nread]
    test eax, eax
    jz .got
    add [rel g_rn], rax
    call sse_feed
    jmp .read
.got:
    mov r13, [rel g_rn]
.req:
    CALL_ABI [rel g_net_fn + 56], [rel g_hreq]                             ; WinHttpCloseHandle
.conn:
    CALL_ABI [rel g_net_fn + 56], rbx
%else
    lea r12, [rel g_hdr]                ; one curl_slist entry per header line
    xor ebx, ebx
.line:
    cmp byte [r12], 0
    je .listed
    mov r13, r12
.eol:
    cmp byte [r13], 13
    je .cut
    inc r13
    jmp .eol
.cut:
    mov byte [r13], 0
    CALL_ABI [rel g_net_fn + 32], rbx, r12                                  ; curl_slist_append
    test rax, rax
    jz .listed
    mov rbx, rax
    lea r12, [r13 + 2]
    jmp .line
.listed:
    mov r12, rbx                        ; the list
    mov r13, -1
    CALL_ABI [rel g_net_fn]                                                 ; curl_easy_init
    test rax, rax
    jz .free
    mov rbx, rax
%macro SETOPT 2                         ; curl_easy_setopt is variadic: al = 0 vector registers
    xor eax, eax
    CALL_ABI [rel g_net_fn + 8], rbx, %1, %2
%endmacro
    SETOPT 10002, [rel g_rqurl]         ; CURLOPT_URL
    SETOPT 10023, r12                   ; CURLOPT_HTTPHEADER
    cmp byte [rel g_get], 0
    je .post
    SETOPT 80, 1                        ; CURLOPT_HTTPGET
    jmp .opts
.post:
    SETOPT 10015, g_req                 ; CURLOPT_POSTFIELDS
    SETOPT 60, [rel g_rlen]             ; CURLOPT_POSTFIELDSIZE
.opts:
    SETOPT 20011, curl_write            ; CURLOPT_WRITEFUNCTION
    SETOPT 78, 30                       ; CURLOPT_CONNECTTIMEOUT (s)
    SETOPT 13, 600                      ; CURLOPT_TIMEOUT (s)
    SETOPT 99, 1                        ; CURLOPT_NOSIGNAL
    CALL_ABI [rel g_net_fn + 16], rbx   ; curl_easy_perform
    mov [rel g_nread], rax
    CALL_ABI [rel g_net_fn + 24], rbx   ; curl_easy_cleanup
    cmp dword [rel g_nread], 0
    jne .free
    mov r13, [rel g_rn]
.free:
    CALL_ABI [rel g_net_fn + 40], r12   ; curl_slist_free_all
%endif
.ret:
    lea rax, [rel g_resp]
    add rax, [rel g_rn]
    mov byte [rax], 0
    mov rax, r13
    pop r13
    pop r12
    pop rbx
    ret

%ifdef LINUX64
; curl_write(rdi = data, rsi = size, rdx = count, rcx = user): libcurl's SysV write callback -> bytes taken
; (0 aborts the transfer when the response buffer is full)
curl_write:
    mov rax, rsi
    imul rax, rdx
    mov r8, [rel g_rn]
    lea r9, [r8 + rax]
    cmp r9, RESP_MAX - 1
    ja .full
    mov [rel g_rn], r9
    mov rsi, rdi
    lea rdi, [rel g_resp]
    add rdi, r8
    mov rcx, rax
    rep movsb
    push rax                            ; the stream so far (SysV callee-saved registers are ours too)
    call sse_feed
    pop rax
    ret
.full:
    xor eax, eax
    ret
%endif
