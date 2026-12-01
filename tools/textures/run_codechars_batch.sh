#!/usr/bin/env bash
# Paint every remaining code-character P1 select column in one unattended run, one character after another.
# Encodes all prompts first (text encoder alone on the GPU), then denoises SEEDS candidates per character in order;
# each finished candidate is logged as "denoised <id> <seed>" in build/selart_new/logs/batch_denoise.log for review.
#   bash tools/textures/run_codechars_batch.sh            # all remaining characters, seeds 1,2,3
#   SEEDS=4,5 ONLY=nud,rat bash tools/textures/run_codechars_batch.sh   # retry chosen ones with new seeds
# GDL_GPU_CAP=0.75 leaves a quarter of the GPU free (default: no cap).
# Full run for the 20 remaining code characters (the 6 Generals/Sumner are done; Pojo dropped):
#   1. this script (paint 3 candidates each, P1 panel)       2. review each <id>_q_s<N>.png against its render
#   3. hd_codechar_finish.py <id>=q_s<N> ... (4x UltraSharpV2 -> approved/<id>_p1.png, manifest p1_approved)
#   4. hd_codechar_variants.py (same painting in all four player frames, silver-only bottom filigree)
#   5. hd_select_codechars.py pack (runtime textures + icons for every player)
set -euo pipefail
cd "$(dirname "$0")/../.."
export HF_HOME=D:/Arcade/AI/hf_cache
PY=C:/Users/meath/Tools/seedvr2/.venv/Scripts/python.exe
T=tools/textures/hd_select_codechars.py
L=build/selart_new/logs; mkdir -p "$L"
ONLY=${ONLY:-get,gep,snm,stk,kjh,pnk,nin,stg,wtr,css,riz,arv,dib,sjb,nud,sch,cel,rat,ga2,gam}
SEEDS=${SEEDS:-1,2,3}
"$PY" -I $T encode --panel --only "$ONLY" > "$L/batch_encode.log" 2>&1
"$PY" -I $T denoise --tag q_ --only "$ONLY" --seeds "$SEEDS" > "$L/batch_denoise.log" 2>&1
echo "batch done: $ONLY seeds $SEEDS"
