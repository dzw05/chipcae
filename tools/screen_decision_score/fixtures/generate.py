"""确定性合成万题输入；不导入评分器，不产生期望答案。"""
import argparse
import json
from pathlib import Path


def generate(directory, count=10000):
    directory = Path(directory)
    directory.mkdir(parents=True, exist_ok=True)
    questions, report, reference = [], [], []
    for i in range(count):
        qid = f"synthetic-{i:05d}"
        questions.append(dict(qid=qid, version=str(i % 3), case=str(i % 2),
                              kind="old_hotspot"))
        reference.append(dict(qid=qid, verdict="worse", location="L"))
        for stage in ("first", "review"):
            report.append(dict(qid=qid, stage=stage, verdict="better", location="X"))
    for name, schema, key, rows in (
        ("questions", "questions", "questions", questions),
        ("report", "report", "answers", report),
        ("reference", "reference", "answers", reference),
    ):
        (directory / f"{name}.json").write_text(
            json.dumps({"schema": f"pm-score-{schema}/1", key: rows},
                       ensure_ascii=False), encoding="utf-8")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("directory")
    parser.add_argument("--count", type=int, default=10000)
    args = parser.parse_args()
    generate(args.directory, args.count)
