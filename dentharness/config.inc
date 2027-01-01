; config.inc - dentasm compile-time configuration.
; The [exporter] block is rewritten by tools/train_export_dnet.py; everything else is hand-tuned.
; Numeric values use %define (not equ) so CALL_ABI can tell constants from labels.

; ---- agent thresholds (FSM states 1-4)
%define MODALITY_MIN_CONF   0.70        ; S1 gate: modality softmax confidence
%define OBJ_THRESH          0.35        ; S2: ROI objectness
%define NMS_IOU             0.45        ; S2: suppress proposals with IoU > this
%define MAX_ROI             8           ; S2/S3: fine batch size (N)
%define PATH_THRESH         0.50        ; S4: emit a pathology when sigmoid >= this
%define CLAHE_CLIP          4           ; S2: histogram clip, in multiples of the mean bin count

; ---- geometry (mirrored by tools/train_export_dnet.py)
%define COARSE_RES          256
%define FINE_RES            224
%define GRID                16

; ---- memory plan (one VRAM arena: weights file, then activation buffers)
%define VRAM_ARENA_BYTES    67108864    ; 64 MiB
%define BUF_XY_BYTES        6422528     ; 8x112x112x32 fp16, block in/out ping-pong (x2)
%define BUF_E_BYTES         25690112    ; 8x112x112x128 fp16, expand output; aliases raw u16 input
%define BUF_D_BYTES         12845056    ; 8x56x56x256 fp16, depthwise output; aliases 8-ch stem input
%define BUF_OUT_BYTES       8192        ; roi grid + head probabilities
%define MAX_STDIN_BYTES     67108864    ; largest raw image accepted on stdin

; ---- model binding [exporter]
%define DNET_NUM_TENSORS    108
%define DNET_UNTRAINED      0
%define DNET_SHA256         0xaa,0x72,0x24,0xa0,0x34,0x27,0x86,0xa7,0x37,0x2c,0xa7,0x92,0x71,0x3a,0xdd,0xc8,0x23,0x82,0xf6,0x0e,0x22,0xfa,0x04,0x09,0x36,0x0d,0x6f,0x74,0x73,0x72,0x29,0xde

; ---- DentLM binding [dentlm] (tools/dentlm.py export rewrites it; zeros = no model exported yet)
%define DBK_SHA256          0xcd,0x17,0xd4,0xad,0x20,0x9a,0xec,0x4f,0x84,0xb6,0x4e,0xee,0x3d,0xf1,0x27,0x2e,0x65,0xa7,0x2a,0x43,0x88,0x79,0x73,0x5e,0x2c,0x2c,0x24,0xf8,0x67,0xe5,0xdd,0xe4  ; dentbank.dbk (tools/dentbank.py build)
%define DLM_TEMP            0.540123
%define DLM_QHAT            0.847958
%define DLM_CALNOTE         "calibrated on 300 held-out title-matching questions, tested on 300: accuracy 73.0% (chance 25%), 90% set coverage 90.3%, mean set size 1.77, ECE 0.048"
%define DLM_SHA256          0x74,0x99,0x31,0xf0,0xd8,0xf6,0x72,0x37,0x49,0x36,0x78,0xc7,0x13,0xff,0x39,0x26,0x27,0x5d,0xe3,0x5f,0x6f,0x9b,0xbe,0xa7,0x89,0x7a,0xf4,0xed,0xf5,0xa8,0x43,0xb8
