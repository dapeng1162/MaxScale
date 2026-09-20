#!/usr/bin/env python3

from __future__ import annotations

import argparse
import concurrent.futures
import json
import os
import re
import string
from collections import Counter
from pathlib import Path
from typing import Any

try:
    from nltk.stem import PorterStemmer
except ImportError:
    PorterStemmer = None


CATEGORY_ORDER = [4, 1, 2, 3]
EXCLUDED_CATEGORY_ORDER = [5]
CATEGORY_LABELS = {
    1: "multi_hop",
    2: "temporal",
    3: "open_domain",
    4: "single_hop",
    5: "adversarial",
}
STEMMER = PorterStemmer() if PorterStemmer else None
ACCURACY_PROMPT = """
Your task is to label an answer to a question as 'CORRECT' or 'WRONG'. You will be given the following data:
    (1) a question (posed by one user to another user),
    (2) a 'gold' (ground truth) answer,
    (3) a generated answer
which you will score as CORRECT/WRONG.

The point of the question is to ask about something one user should know about the other user based on their prior conversations.
The gold answer will usually be a concise and short answer that includes the referenced topic.
The generated answer might be much longer, but you should be generous with your grading - as long as it touches on the same topic as the gold answer, it should be counted as CORRECT.

For time related questions, the gold answer will be a specific date, month, year, etc. The generated answer might be much longer or use relative time references, but you should be generous with your grading - as long as it refers to the same date or time period as the gold answer, it should be counted as CORRECT.

Question: {question}
Gold answer: {gold_answer}
Generated answer: {generated_answer}

Just return the label CORRECT or WRONG in a JSON object with the key "label".
"""


def normalize_answer(text: object) -> str:
    normalized = str(text).replace(",", "").lower()
    normalized = "".join(ch for ch in normalized if ch not in set(string.punctuation))
    normalized = re.sub(r"\b(a|an|the|and)\b", " ", normalized)
    return " ".join(normalized.split())


def stem_words(text: object) -> list[str]:
    words = normalize_answer(text).split()
    if STEMMER:
        return [STEMMER.stem(word) for word in words]
    return words


def exact_token_f1(prediction: object, ground_truth: object) -> float:
    prediction_tokens = stem_words(prediction)
    ground_truth_tokens = stem_words(ground_truth)
    common = Counter(prediction_tokens) & Counter(ground_truth_tokens)
    overlap = sum(common.values())

    if overlap == 0:
        return 0.0

    precision = overlap / len(prediction_tokens)
    recall = overlap / len(ground_truth_tokens)
    return (2 * precision * recall) / (precision + recall)


def official_eval_f1(prediction: object, ground_truth: object) -> float:
    prediction_tokens = set(simple_tokenize(prediction))
    ground_truth_tokens = set(simple_tokenize(ground_truth))
    common_tokens = prediction_tokens & ground_truth_tokens

    if not prediction_tokens or not ground_truth_tokens or not common_tokens:
        return 0.0

    precision = len(common_tokens) / len(prediction_tokens)
    recall = len(common_tokens) / len(ground_truth_tokens)
    return (2 * precision * recall) / (precision + recall)


def simple_tokenize(text: object) -> list[str]:
    return str(text).lower().replace(".", " ").replace(",", " ").replace("!", " ").replace("?", " ").split()


def split_answers(text: object) -> list[str]:
    return [part.strip() for part in str(text).split(",") if part.strip()]


def multi_answer_f1(prediction: object, ground_truth: object) -> float:
    predictions = split_answers(prediction)
    ground_truths = split_answers(ground_truth)
    if not predictions or not ground_truths:
        return 0.0

    total = 0.0
    for answer in ground_truths:
        total += max(exact_token_f1(candidate, answer) for candidate in predictions)
    return total / len(ground_truths)


def legacy_score_item(item: dict) -> float:
    category = int(item["category"])
    response = str(item.get("response", ""))

    if category == 1:
        return multi_answer_f1(response, item.get("answer", ""))
    if category in [2, 3, 4]:
        answer = str(item.get("answer", ""))
        if category == 3:
            answer = answer.split(";")[0].strip()
        return exact_token_f1(response, answer)
    if category == 5:
        lowered = response.lower()
        if "no information available" in lowered or "not mentioned" in lowered:
            return 1.0
        return 0.0
    raise ValueError(f"Unsupported LoCoMo category: {category}")


def score_item_f1(item: dict) -> float:
    return official_eval_f1(item.get("response", ""), item.get("answer", ""))


def iter_items(results: dict) -> list[dict]:
    ordered_items = []
    for key in sorted(results.keys(), key=lambda value: int(value) if str(value).isdigit() else str(value)):
        ordered_items.extend(results[key])
    return ordered_items


class LlmJudge:
    def __init__(self) -> None:
        try:
            from openai import OpenAI
        except ImportError as exc:
            raise RuntimeError("LLM judge requires the openai package") from exc

        kwargs = {}
        api_key = os.getenv("JUDGE_API_KEY") or os.getenv("OPENAI_API_KEY")
        base_url = os.getenv("JUDGE_BASE_URL") or os.getenv("OPENAI_BASE_URL")
        if api_key:
            kwargs["api_key"] = api_key
        if base_url:
            kwargs["base_url"] = base_url
        self.client = OpenAI(**kwargs)
        self.model = os.getenv("JUDGE_MODEL") or os.getenv("MODEL") or "gpt-4o-mini"
        self.extra_body = self._json_env("JUDGE_EXTRA_BODY")

    def _json_env(self, name: str) -> dict[str, Any]:
        raw = os.getenv(name, "").strip()
        if not raw:
            return {}
        value = json.loads(raw)
        if not isinstance(value, dict):
            raise ValueError(f"{name} must be a JSON object")
        return value

    def score(self, item: dict) -> float:
        request = {
            "model": self.model,
            "messages": [
                {
                    "role": "user",
                    "content": ACCURACY_PROMPT.format(
                        question=item.get("question", ""),
                        gold_answer=item.get("answer", ""),
                        generated_answer=item.get("response", ""),
                    ),
                }
            ],
            "response_format": {"type": "json_object"},
            "temperature": 0.0,
        }
        if self.extra_body:
            request["extra_body"] = self.extra_body

        last_error = None
        for _ in range(3):
            try:
                response = self.client.chat.completions.create(**request)
                content = response.choices[0].message.content or "{}"
                label = json.loads(extract_json(content)).get("label", "").strip().upper()
                return 1.0 if label == "CORRECT" else 0.0
            except Exception as exc:
                last_error = exc
        raise RuntimeError(f"LLM judge failed: {last_error}") from last_error


def extract_json(text: str) -> str:
    stripped = text.strip()
    if stripped.startswith("{") and stripped.endswith("}"):
        return stripped
    match = re.search(r"\{.*\}", stripped, flags=re.DOTALL)
    if match:
        return match.group(0)
    return stripped


def judge_scores(items: list[dict], workers: int) -> dict[int, float]:
    judge = LlmJudge()
    scores: dict[int, float] = {}

    def evaluate(index_and_item):
        index, item = index_and_item
        return index, judge.score(item)

    with concurrent.futures.ThreadPoolExecutor(max_workers=max(1, workers)) as executor:
        for index, score in executor.map(evaluate, enumerate(items)):
            scores[index] = score
    return scores


def aggregate_scores(items: list[dict], metric: str, judge_workers: int) -> dict:
    official_items = [item for item in items if int(item["category"]) not in EXCLUDED_CATEGORY_ORDER]
    excluded_items = [item for item in items if int(item["category"]) in EXCLUDED_CATEGORY_ORDER]
    f1_by_index = {index: score_item_f1(item) for index, item in enumerate(official_items)}
    judge_by_index = judge_scores(official_items, judge_workers) if metric == "llm_judge" else {}

    totals = {category: 0.0 for category in CATEGORY_ORDER}
    counts = {category: 0 for category in CATEGORY_ORDER}
    f1_totals = {category: 0.0 for category in CATEGORY_ORDER}
    scored_items = []

    for index, item in enumerate(official_items):
        category = int(item["category"])
        f1_score = f1_by_index[index]
        score = judge_by_index[index] if metric == "llm_judge" else f1_score
        totals[category] += score
        f1_totals[category] += f1_score
        counts[category] += 1
        scored_items.append(
            {
                "question": item.get("question", ""),
                "category": category,
                "score": round(score, 6),
                "f1_score": round(f1_score, 6),
                "answer": item.get("answer", ""),
                "response": item.get("response", ""),
            }
        )

    total_questions = sum(counts.values())
    overall = sum(totals.values()) / total_questions if total_questions else 0.0
    f1_overall = sum(f1_totals.values()) / total_questions if total_questions else 0.0
    category_scores = {}
    f1_category_scores = {}

    for category in CATEGORY_ORDER:
        count = counts[category]
        category_scores[CATEGORY_LABELS[category]] = {
            "category": category,
            "count": count,
            "score": round(totals[category] / count, 6) if count else 0.0,
        }
        f1_category_scores[CATEGORY_LABELS[category]] = {
            "category": category,
            "count": count,
            "score": round(f1_totals[category] / count, 6) if count else 0.0,
        }

    legacy_total = sum(legacy_score_item(item) for item in items)
    legacy_overall = legacy_total / len(items) if items else 0.0
    excluded_scores = {}
    for category in EXCLUDED_CATEGORY_ORDER:
        category_items = [item for item in excluded_items if int(item["category"]) == category]
        total = sum(legacy_score_item(item) for item in category_items)
        excluded_scores[CATEGORY_LABELS[category]] = {
            "category": category,
            "count": len(category_items),
            "score": round(total / len(category_items), 6) if category_items else 0.0,
        }

    return {
        "scoring_mode": f"official_mem0_locomo_{metric}_excluding_category_5",
        "stemming": "nltk_porter" if STEMMER else "identity_fallback",
        "metric": metric,
        "total_questions": total_questions,
        "total_questions_including_excluded": len(items),
        "excluded_categories": EXCLUDED_CATEGORY_ORDER,
        "overall_score": round(overall, 6),
        "category_scores": category_scores,
        "f1_overall_score": round(f1_overall, 6),
        "f1_category_scores": f1_category_scores,
        "legacy_with_adversarial_score": round(legacy_overall, 6),
        "excluded_category_scores": excluded_scores,
        "items": scored_items,
    }


def main() -> int:
    parser = argparse.ArgumentParser(description="Score MaxScale mem0 search results with official LoCoMo QA logic.")
    parser.add_argument("--input-file", type=Path, required=True)
    parser.add_argument("--output-file", type=Path, required=True)
    parser.add_argument("--metric", choices=["f1", "llm_judge"], default=os.getenv("LOCOMO_SCORER_METRIC", "f1"))
    parser.add_argument("--judge-workers", type=int, default=int(os.getenv("LOCOMO_JUDGE_MAX_WORKERS", "4")))
    args = parser.parse_args()

    results = json.loads(args.input_file.read_text())
    summary = aggregate_scores(iter_items(results), args.metric, args.judge_workers)
    args.output_file.write_text(json.dumps(summary, indent=2) + "\n")

    print(
        json.dumps(
            {
                "scoring_mode": summary["scoring_mode"],
                "stemming": summary["stemming"],
                "total_questions": summary["total_questions"],
                "overall_score": summary["overall_score"],
                "category_scores": summary["category_scores"],
                "output_file": str(args.output_file),
            },
            indent=2,
        )
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
