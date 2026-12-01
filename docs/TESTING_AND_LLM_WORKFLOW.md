# Build, test and ask an LLM for BYlink code

## Requirements

For the BYlink compiler and scalar BYAI programs:
- C++20 compiler (`g++` or `clang++`).
- CMake 3.20+ and GNU Make.
- Clang on `PATH` to compile standard BYlink programs to native executables.

For OpenGL scenes (`.bygl`):
- C++17 compiler (`clang++`, `g++` or `c++`).
- GLFW 3 development files.
- Desktop OpenGL development headers and libraries.
- `pkg-config`.

Debian/Ubuntu/WSL packages:

```sh
sudo apt update
sudo apt install -y build-essential cmake make clang pkg-config libglfw3-dev libgl1-mesa-dev
```

## Build and test

```sh
make
make test
make test-research
make llm-smoke
make bygl-emit-cpp
```

`make test` builds the compiler and runs the C++ test suite, including BYGL parser and C++ generation tests. `make bygl-emit-cpp` parses the OpenGL example and emits generated C++ without requiring GLFW at compile/link time. `make opengl-check` checks whether the GLFW and OpenGL development packages are installed.

## Ask an LLM for an OpenGL scene

Use `docs/LLM_BYGL_PROMPT.txt`. Replace `{{REQUEST}}` with your scene description. Ask the model to return BYGL 2 only, not BYGL 1, C++, GLSL or OpenGL API calls.

Example request:

```text
Create a 3D scene with a large blue rotating cube, two smaller orange and green spheres, a floor grid, a dark background and the title WOLLOWRODK in the upper-left corner.
```

Save the answer as `scene.bygl`. Compile and run:

```sh
./build/bylc scene.bygl -o build/scene
./build/scene
```

Press Escape to close the window. To inspect the generated C++ without linking OpenGL:

```sh
./build/bylc scene.bygl --emit-cpp -o build/scene.cpp
```

If you use another compiler:

```sh
./build/bylc scene.bygl --cxx g++ -o build/scene
```

The OpenGL build uses `pkg-config` to locate GLFW and OpenGL libraries. If those dependencies are absent, `bylc` prints the installation command rather than returning `UNSUPPORTED` for a valid BYGL scene.

## Ask an LLM for a scalar program

Use `docs/LLM_PROMPT_TEMPLATE.txt` for the existing BYAI subset. Replace `{{TASK}}` with one task, save the answer as `program.byai`, then:

```sh
./build/bylc program.byai -o program
./program
printf 'exit code: %s\n' "$?"
```

For `Calculate 1 + 1`, the expected process exit code is `2`.

## Current scope

BYGL v1 supports a real GLFW desktop window, OpenGL 2.1 compatibility rendering, camera, grid, cube, sphere, 3D line, global time-based rotation, 2D rectangle, 2D circle and basic bitmap text. The text font is a small built-in 5x7 ASCII font. It does not yet support arbitrary shaders, textures, loaded 3D models, mouse/keyboard callbacks or general-purpose scene scripting. See `docs/OPENGL.md` for the exact grammar and limitations.

The scalar BYAI path remains separate. Its compiler currently has no general stdin/stdout, pointers, arrays, structs or floating-point support. The Neural Bridge research code is not yet a trained latent communication system; successful compiler and BYGL tests do not prove the neural research hypothesis.

## Planner channel and measurement variants

`docs/LLM_BYGL_PROMPT.txt` ends at `REQUEST:`. A harness may append a planner agent's plan between `<bop>` and `<eop>`, or `PREVIOUS:` and `ERROR:` (a rejected program and its compiler message) for one repair turn. This follows the sender/actor layout of Interlat (Du et al., ACL 2026): the plan sits after the task instruction and before the actor's answer.

| Variant | Input after `REQUEST:` |
|---|---|
| No-Comm | nothing |
| Text | planner plan between `<bop>` and `<eop>` |
| Latent | same positions filled with projected last hidden states; needs open weights and a trained adapter, not implemented here |

Record, per variant and per task: compile success, prompt tokens and output tokens separately, repair turns, and whether the program runs. The prompt is 3,048 bytes (869 to 872 tokens with cl100k, o200k and llama3, 901 with the legacy Claude tokenizer); the previous one was 1,392 bytes (407 to 421 tokens). Its effect on validity and on total tokens per verified program is unmeasured.

### Prompt A/B evaluation

```
export ANTHROPIC_API_KEY=...
python3 bench/bygl_prompt/eval.py --bylc build/bylc --model MODEL --repair \
  --prompt old=bench/bygl_prompt/baseline_prompt.txt --prompt new=docs/LLM_BYGL_PROMPT.txt
```

Each request in `bench/bygl_prompt/requests.txt` is sent with each prompt; the answer is checked with `bylc --emit-cpp` (parse and emit only, the generated C++ is not built). The table reports first-pass and final success, input and output tokens per call, and total tokens per compiled program. Rows go to `bygl_prompt_results.jsonl`. Use `--samples N` for repeats.
