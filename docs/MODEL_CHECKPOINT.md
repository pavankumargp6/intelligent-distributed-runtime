# Versioned model checkpoint inference (Phase 7E)

Phase 7E adds artifact identity to the separate Phase 7D inference service.
It supports the fixed 32-input, 64-hidden-unit ReLU, 8-output FP32 MLP only.
It does not load arbitrary model architectures, ONNX, PyTorch pickles, or
large language models; it is not integrated with the durable task scheduler.

## Data flow

```mermaid
flowchart TD
    A[Operator-provided checkpoint] --> C[Read bounded immutable snapshot]
    B[Trusted SHA-256] --> D{Digest, format and range valid?}
    C --> D
    D -->|No| E[Reject before engine start]
    D -->|Yes| F[Native LOAD_CHECKPOINT]
    F --> G[CPU reference backend or CUDA arena]
    H[Loopback HTTP request] --> I[Bounded batcher]
    I --> G
    G --> J[Logits and model digest]
```

## Artifact contract

The file is exactly 10,536 bytes: an eight-byte ASCII magic/version
(`IDRMLP1\n`) followed by 2,632 little-endian IEEE-754 binary32 values.
The flat order is:

| Segment | Count | Layout |
|---|---:|---|
| Hidden weights | 2,048 | 64 rows × 32 inputs |
| Hidden biases | 64 | One per hidden unit |
| Output weights | 512 | 8 rows × 64 hidden units |
| Output biases | 8 | One per output |

Weights must be finite and in [-4, 4]. JSON import accepts only a flat
array of exactly 2,632 numbers and reads at most 256 KiB + 1 byte;
the converter refuses to overwrite an existing output. It does not
deserialize executable objects or download a model.

## Reproduce

From the development branch:

```bash
make inference test-phase7e-cpu
# Create a deterministic fixture (not trained weights).
python3 -c 'import json; print(json.dumps([(i%17-8)/32 for i in range(2632)]))' > /tmp/idr-weights.json
# Use a new output filename for each conversion.
digest=$(python3 inference/checkpoint.py --weights-json /tmp/idr-weights.json --output /tmp/idr-model.idr)
python3 inference/service.py --backend cpu --binary build/idr-inference \
  --checkpoint /tmp/idr-model.idr --checkpoint-sha256 "$digest"
```

In another terminal, check `curl http://127.0.0.1:8081/health`.
The response identifies the model by `model_sha256`, not `model_seed`.
To supply an inference row:

```bash
python3 -c 'import json; print(json.dumps({"features":[0.1]*32}))' |
  curl -sS -H 'Content-Type: application/json' --data-binary @- http://127.0.0.1:8081/infer
```

For a physical NVIDIA GPU, compile with the appropriate architecture
(e.g. SM75 for Tesla T4) and run the full native inference tests:

```bash
make test-phase7d-native test-phase7e-native \
  'CUDA_ARCH=-gencode arch=compute_75,code=sm_75 -gencode arch=compute_75,code=compute_75'
python3 inference/service.py --backend cuda --binary build/idr-inference-cuda \
  --budget 23840 --checkpoint /tmp/idr-model.idr --checkpoint-sha256 "$digest"
```

The pinned digest should normally come from a trusted release manifest
or trusted operator configuration, rather than from the model supplier's
unverified input. The digest pins bytes; it is not a signature or a trust
decision. The service reads one bounded snapshot, checks length, version,
digest and weight validity **before** starting the native child, then sends
those same payload bytes. The native child independently validates payload
size and weight range; it is not a public network endpoint and does not
itself verify a file digest. CUDA startup and allocation fail closed, with
no implicit CPU or generated-weight fallback. Seed mode remains supported
with `--seed` (defaults to 42), mutually exclusive with checkpoint mode.

The CUDA arena retains the Phase 7D logical budget of 23,840 bytes (weights
plus batch workspace). This is not a global GPU resource isolation claim.
No checkpoint reload, model registry, training, accuracy measurement,
multi-model routing, remote artifact fetch, or production inference SLA
is provided. Local fixture correctness is not evidence of speedup.

See [validation ledger](PHASE7E_VALIDATION.md) for measured gate outcomes.
