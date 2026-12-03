#!/usr/bin/env python3
"""Prepare or verify an explicitly authorized, encrypted peer dataset."""

import argparse
import calendar
from datetime import datetime, timedelta, timezone
import gzip
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
from tempfile import TemporaryDirectory
import time


MONTHS = (3, 6, 12, 24)
WIRE_LIMIT = 1_000_000_000
RECORD_LIMIT = 16 * 1024
PLAIN_LIMIT = 4 * WIRE_LIMIT
MILLISECOND = timedelta(milliseconds=1)
EPOCH = datetime(1970, 1, 1, tzinfo=timezone.utc)
CATALOG = "token-catalog"
EVENTS = "token-events"
MARKET = "market-observations"
COMMON = {"chain", "token_id", "source", "observed_at_ms"}
FIELDS = {
    CATALOG: COMMON | {"name", "symbol"},
    EVENTS: COMMON | {"block_height", "block_hash", "transaction_index", "transaction_hash", "event_index",
                      "event_type", "amount"},
    MARKET: COMMON | {"interval", "currency", "open", "high", "low", "close"},
}
SPOT_FIELDS = COMMON | {"interval", "currency", "price"}


def read_policy(path, peer, dataset):
    policy = json.loads(path.read_text(encoding="utf-8"))
    identity = policy["identity"]
    if not re.fullmatch(r"[a-zA-Z0-9_.:-]{1,128}", identity) or identity == peer:
        raise ValueError("invalid local identity or peer")
    entry = policy["peers"].get(peer, {})
    allowed = entry.get("sources", {}).get(dataset, [])
    if not isinstance(allowed, list) or not allowed or not all(isinstance(source, str) for source in allowed):
        raise ValueError(f"sharing {dataset} with {peer} is disabled")
    own = path.parent / policy["certificate"]
    remote = path.parent / entry["certificate"]
    return identity, own, remote, allowed


def cutoff(through, months):
    if months not in MONTHS:
        raise ValueError("history window must be 3, 6, 12 or 24 months")
    if type(through) is not int or through <= 0:
        raise ValueError("invalid history timestamp")
    date = EPOCH + through * MILLISECOND
    year, month = divmod(date.year * 12 + date.month - 1 - months, 12)
    month += 1
    start = date.replace(year=year, month=month, day=min(date.day, calendar.monthrange(year, month)[1]))
    return (start - EPOCH) // MILLISECOND


def validate_record(row, dataset, allowed):
    if not isinstance(row, dict):
        raise ValueError("dataset records must be objects")
    fields = SPOT_FIELDS if dataset == MARKET and row.get("interval") == "spot" else FIELDS[dataset]
    if row.keys() != fields:
        raise ValueError(f"unexpected fields in {dataset} record")
    if row["source"] not in allowed:
        raise ValueError(f"source is not allowed to share {dataset}")
    integers = {"observed_at_ms", "block_height", "transaction_index", "event_index"}
    for key, value in row.items():
        if key in integers:
            if type(value) is not int or not 0 <= value <= 2**53 - 1:
                raise ValueError(f"invalid {key}")
        elif (not isinstance(value, str) or not value or len(value) > 1024
              or any(ord(char) < 32 or ord(char) == 127 for char in value)):
            raise ValueError(f"invalid {key}")
    if dataset == EVENTS:
        for key in ("block_hash", "transaction_hash"):
            if not re.fullmatch(r"(?:0x)?[0-9a-f]{64}", row[key]):
                raise ValueError(f"invalid {key}")
        if not re.fullmatch(r"[0-9]{1,80}", row["amount"]):
            raise ValueError("event amount must be an integer string in base units")
        if row["event_type"] not in ("transfer", "mint", "burn", "approval"):
            raise ValueError("unsupported token event")
    if dataset == MARKET:
        if row["interval"] not in ("spot", "1h", "1d", "1w"):
            raise ValueError("unsupported market interval")
        prices = ("price",) if row["interval"] == "spot" else ("open", "high", "low", "close")
        for key in prices:
            if not re.fullmatch(r"[0-9]{1,40}(?:\.[0-9]{1,40})?", row[key]):
                raise ValueError(f"invalid decimal candle field {key}")
    return row["observed_at_ms"]


def records(file):
    total = 0
    while line := file.readline(RECORD_LIMIT + 1):
        total += len(line)
        if len(line) > RECORD_LIMIT or total > PLAIN_LIMIT:
            raise ValueError("record stream exceeds its size limit")
        yield json.loads(line)


def encode(value):
    return json.dumps(value, ensure_ascii=True, sort_keys=True, separators=(",", ":")).encode() + b"\n"


def digest(path):
    with path.open("rb") as file:
        return hashlib.file_digest(file, "sha256").hexdigest()


def openssl(*args):
    subprocess.run(["openssl", "cms", *args], check=True)


def publish(args):
    identity, own, remote, allowed = read_policy(args.policy, args.peer, args.dataset)
    through = time.time_ns() // 1_000_000
    start = cutoff(through, args.months)
    with TemporaryDirectory(prefix=".peer-history-", dir=args.output.parent) as directory:
        work = Path(directory)
        payload = work / "records.jsonl.gz"
        count = 0
        plain_bytes = 0
        with args.input.open("rb") as source, gzip.open(payload, "wb") as output:
            for row in records(source):
                observed = validate_record(row, args.dataset, allowed)
                if observed > through:
                    raise ValueError("record is newer than the export")
                if args.dataset == CATALOG or observed >= start:
                    canonical = encode(row)
                    plain_bytes += len(canonical)
                    if len(canonical) > RECORD_LIMIT or plain_bytes > PLAIN_LIMIT:
                        raise ValueError("canonical record stream exceeds its size limit")
                    output.write(canonical)
                    count += 1
        if payload.stat().st_size >= WIRE_LIMIT:
            raise ValueError("compressed dataset exceeds the transfer budget")
        manifest = {"schema": 1, "dataset": args.dataset, "publisher": identity, "recipient": args.peer,
                    "months": args.months, "window_start_ms": start, "through_ms": through,
                    "records": count, "payload_sha256": digest(payload)}
        archive = work / "dataset"
        with archive.open("wb") as output, payload.open("rb") as data:
            output.write(encode(manifest))
            shutil.copyfileobj(data, output)
        signed = work / "signed.der"
        openssl("-sign", "-stream", "-binary", "-nodetach", "-md", "sha256", "-in", archive, "-signer", own,
                "-inkey", args.key, "-outform", "DER", "-out", signed)
        sealed = work / "sealed.der"
        openssl("-encrypt", "-stream", "-binary", "-aes-256-gcm", "-in", signed, "-outform", "DER", "-out", sealed, remote)
        if sealed.stat().st_size >= WIRE_LIMIT:
            raise ValueError("encrypted dataset exceeds the transfer budget")
        os.link(sealed, args.output)


def receive(args):
    identity, own, remote, allowed = read_policy(args.policy, args.peer, args.dataset)
    if args.input.stat().st_size >= WIRE_LIMIT or args.output.exists():
        raise ValueError("bundle is oversized or the destination already exists")
    with TemporaryDirectory(prefix=".peer-history-", dir=args.output.parent) as directory:
        work = Path(directory)
        signed = work / "signed.der"
        openssl("-decrypt", "-binary", "-inform", "DER", "-in", args.input, "-recip", own,
                "-inkey", args.key, "-out", signed)
        archive = work / "dataset"
        # Only the certificate pinned by the operator may verify this signature.
        openssl("-verify", "-binary", "-inform", "DER", "-in", signed, "-nointern", "-noverify",
                "-certfile", remote, "-out", archive)
        staged = work / "verified"
        staged.mkdir()
        payload = staged / "records.jsonl.gz"
        with archive.open("rb") as source, payload.open("xb") as target:
            header = source.readline(8193)
            if len(header) > 8192 or not header.endswith(b"\n"):
                raise ValueError("missing or oversized signed manifest")
            manifest = json.loads(header)
            shutil.copyfileobj(source, target)
        (staged / "manifest.json").write_bytes(header)
        if (manifest["schema"] != 1 or manifest["dataset"] != args.dataset or manifest["publisher"] != args.peer
                or manifest["recipient"] != identity or manifest["months"] != args.months
                or digest(payload) != manifest["payload_sha256"]
                or manifest["window_start_ms"] != cutoff(manifest["through_ms"], manifest["months"])):
            raise ValueError("signed manifest does not match the authorized transfer")
        count = 0
        with gzip.open(payload, "rb") as file:
            for row in records(file):
                observed = validate_record(row, args.dataset, allowed)
                if observed > manifest["through_ms"] or (args.dataset != CATALOG and observed < manifest["window_start_ms"]):
                    raise ValueError("record is outside the signed history window")
                count += 1
        if count != manifest["records"]:
            raise ValueError("record count does not match the manifest")
        staged.rename(args.output)


def check_budget(bundles):
    if any(not bundle.is_file() for bundle in bundles):
        raise ValueError("each bundle must be a file")
    total = sum(bundle.stat().st_size for bundle in bundles)
    if total >= WIRE_LIMIT:
        raise ValueError("selected bundles exceed the combined transfer budget")
    print(total)


def main():
    os.umask(0o077)
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest="command", required=True)
    budget = commands.add_parser("check-budget")
    budget.add_argument("bundles", nargs="+", type=Path)
    for command in ("publish", "receive"):
        action = commands.add_parser(command)
        action.add_argument("--dataset", choices=FIELDS, required=True)
        action.add_argument("--peer", required=True)
        action.add_argument("--policy", type=Path, required=True)
        action.add_argument("--key", type=Path, required=True)
        action.add_argument("--input", type=Path, required=True)
        action.add_argument("--output", type=Path, required=True)
        action.add_argument("--months", type=int, choices=MONTHS,
                            default=os.environ.get("FORTIS_PEER_HISTORY_MONTHS", "6"))
    args = parser.parse_args()
    try:
        if args.command == "check-budget":
            check_budget(args.bundles)
        else:
            (publish if args.command == "publish" else receive)(args)
    except (OSError, KeyError, TypeError, ValueError, EOFError, OverflowError, subprocess.CalledProcessError) as error:
        parser.exit(1, f"peer history: {error}\n")


if __name__ == "__main__":
    main()
