import argparse
import json
import os
import subprocess
import sys
import tempfile
import urllib.request
from pathlib import Path

DEFAULT_URL = "https://api.anthropic.com/v1/messages"


def call_model(url, key, model, text, max_tokens, temperature):
    payload = {"model": model, "max_tokens": max_tokens, "messages": [{"role": "user", "content": text}]}
    if temperature is not None:
        payload["temperature"] = temperature
    request = urllib.request.Request(
        url,
        json.dumps(payload).encode(),
        {"content-type": "application/json", "x-api-key": key, "anthropic-version": "2023-06-01"},
    )
    with urllib.request.urlopen(request, timeout=300) as response:
        data = json.load(response)
    answer = "".join(block.get("text", "") for block in data["content"] if block.get("type") == "text")
    return answer.strip(), data["usage"]["input_tokens"], data["usage"]["output_tokens"]


def compile_bygl(bylc, program, directory):
    source = Path(directory) / "program.bygl"
    source.write_text(program, encoding="utf-8")
    result = subprocess.run(
        [bylc, str(source), "--emit-cpp", "-o", str(Path(directory) / "program.cpp")],
        capture_output=True,
        text=True,
    )
    return result.returncode == 0, (result.stderr or result.stdout).strip()


def run_case(args, key, template, request, directory):
    prompt = template.replace("{{REQUEST}}", request)
    program, tokens_in, tokens_out = call_model(args.api_url, key, args.model, prompt, args.max_tokens, args.temperature)
    calls = [(tokens_in, tokens_out)]
    if program == "UNSUPPORTED":
        return {"status": "unsupported", "repaired": False, "calls": calls, "error": ""}
    ok, error = compile_bygl(args.bylc, program, directory)
    first_pass = ok
    if not ok and args.repair:
        repair_prompt = prompt + "\nPREVIOUS:\n" + program + "\nERROR:\n" + error
        program, tokens_in, tokens_out = call_model(args.api_url, key, args.model, repair_prompt, args.max_tokens, args.temperature)
        calls.append((tokens_in, tokens_out))
        ok, error = compile_bygl(args.bylc, program, directory)
    return {
        "status": "ok" if ok else "error",
        "first_pass": first_pass,
        "repaired": ok and not first_pass,
        "calls": calls,
        "error": "" if ok else error,
    }


def summarize(label, rows):
    total = len(rows)
    first = sum(1 for row in rows if row["status"] == "ok" and not row["repaired"])
    final = sum(1 for row in rows if row["status"] == "ok")
    calls = [call for row in rows for call in row["calls"]]
    tokens_in = sum(call[0] for call in calls)
    tokens_out = sum(call[1] for call in calls)
    per_program = (tokens_in + tokens_out) / final if final else float("inf")
    return (
        f"{label:<14}{total:>5}{first / total:>9.0%}{final / total:>9.0%}"
        f"{tokens_in / len(calls):>11.0f}{tokens_out / len(calls):>11.0f}{per_program:>14.0f}"
    )


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--prompt", action="append", required=True, metavar="LABEL=PATH")
    parser.add_argument("--bylc", required=True)
    parser.add_argument("--model", required=True)
    parser.add_argument("--requests", default=str(Path(__file__).with_name("requests.txt")))
    parser.add_argument("--samples", type=int, default=1)
    parser.add_argument("--repair", action="store_true")
    parser.add_argument("--max-tokens", type=int, default=4096)
    parser.add_argument("--temperature", type=float)
    parser.add_argument("--api-url", default=DEFAULT_URL)
    parser.add_argument("--out", default="bygl_prompt_results.jsonl")
    args = parser.parse_args()

    key = os.environ.get("ANTHROPIC_API_KEY")
    if not key:
        sys.exit("ANTHROPIC_API_KEY is not set")
    requests = [line.strip() for line in Path(args.requests).read_text(encoding="utf-8").splitlines() if line.strip()]
    prompts = []
    for spec in args.prompt:
        label, _, path = spec.partition("=")
        prompts.append((label, Path(path).read_text(encoding="utf-8").replace("\r\n", "\n")))

    results = {label: [] for label, _ in prompts}
    with open(args.out, "w", encoding="utf-8") as out, tempfile.TemporaryDirectory() as directory:
        for request in requests:
            for sample in range(args.samples):
                for label, template in prompts:
                    row = run_case(args, key, template, request, directory)
                    row.update(prompt=label, request=request, sample=sample)
                    results[label].append(row)
                    out.write(json.dumps(row) + "\n")
                    out.flush()
                    print(f"{label:<14}{row['status']:<12}{request[:60]}", file=sys.stderr)

    print(f"{'prompt':<14}{'n':>5}{'first':>9}{'final':>9}{'in/call':>11}{'out/call':>11}{'tok/program':>14}")
    for label, _ in prompts:
        print(summarize(label, results[label]))


if __name__ == "__main__":
    main()
