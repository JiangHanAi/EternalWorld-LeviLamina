"""Conservative recipe-value certificate for an operator-reviewed snapshot.

No server files are read implicitly and nothing is installed or approved.
All costs are integer minor units. A nonincreasing additive potential proves
that any finite composition of the listed transformations cannot increase
recyclable value, including recipes with multiple inputs and byproducts.
"""
import argparse
import hashlib
import json
import re
import sys
from pathlib import Path

MAX_JSON = 8 * 1024 * 1024
MAX_ITEMS = 8192
MAX_RECIPES = 32768
MAX_VALUE = 10**9
ITEM = re.compile(r"[a-z0-9_.-]+:[a-z0-9_./-]+\Z")
MARKET = {
    "minecraft:" + k for k in (
        "bread", "torch", "iron_ingot", "leather", "paper", "ink_sac",
        "oak_log", "spruce_log", "birch_log", "jungle_log", "acacia_log",
        "dark_oak_log", "cobblestone"
    )
}
# Upper endpoints of the existing published recycle reference ranges,
# rounded upward to a whole minor unit per item.
RECYCLE = {
    **{"minecraft:" + x: 75 for x in ("wheat", "carrot", "potato")},
    **{"minecraft:" + x: 94 for x in ("sugar_cane", "reeds", "oak_log",
       "spruce_log", "birch_log", "jungle_log", "acacia_log", "dark_oak_log")},
    "minecraft:cobblestone": 19,
    "minecraft:iron_ingot": 625,
    "minecraft:rotten_flesh": 32,
    "minecraft:bone": 32,
    "minecraft:gunpowder": 188,
}


def require(ok, message):
    if not ok:
        raise ValueError(message)


def unique_object(pairs):
    out = {}
    for key, val in pairs:
        require(key not in out, "duplicate JSON object key")
        out[key] = val
    return out


def parse(raw):
    require(0 < len(raw) <= MAX_JSON, "invalid JSON byte count")
    return json.loads(raw.decode("utf-8"), object_pairs_hook=unique_object,
                      parse_constant=lambda _: (_ for _ in ()).throw(ValueError("nonfinite value")))


def fields(obj, keys):
    require(type(obj) is dict and set(obj) == set(keys), "unknown/missing object fields")


def integer(v, lower, upper):
    require(type(v) is int and lower <= v <= upper, "invalid bounded integer")
    return v


def item_id(v):
    require(type(v) is str and 1 <= len(v) <= 128 and ITEM.fullmatch(v), "invalid item identifier")
    return v


def potential_sum(items, values):
    require(type(items) is dict and 0 < len(items) <= 64, "invalid recipe side")
    total = 0
    for item, qty in items.items():
        item_id(item)
        require(item in values, "recipe item has no reviewed value: " + item)
        total += integer(qty, 1, 10**6) * values[item]
    return total


def audit(recipe_bytes, policy_bytes):
    snapshot, policy = parse(recipe_bytes), parse(policy_bytes)
    fields(snapshot, ("recipes",))
    fields(policy, ("potential_minor", "market"))
    values, market = policy["potential_minor"], policy["market"]
    require(type(values) is dict and 0 < len(values) <= MAX_ITEMS, "invalid potential table")
    for item, value in values.items():
        item_id(item)
        integer(value, 0, MAX_VALUE)
    for item, ceiling in RECYCLE.items():
        require(item in values and values[item] >= ceiling, "recycle upper bound missing or too low: " + item)
    recipes = snapshot["recipes"]
    require(type(recipes) is list and 0 < len(recipes) <= MAX_RECIPES, "empty/oversized recipe snapshot")
    ids = set()
    for recipe in recipes:
        fields(recipe, ("id", "inputs", "outputs"))
        rid = item_id(recipe["id"])
        require(rid not in ids, "duplicate recipe identifier")
        ids.add(rid)
        cost = potential_sum(recipe["inputs"], values)
        result = potential_sum(recipe["outputs"], values)
        require(result <= cost, "recipe increases recycle potential: " + rid)
    require(type(market) is dict and 0 < len(market) <= len(MARKET), "invalid market table")
    rows = []
    for item, price in sorted(market.items()):
        require(item in MARKET and item in values, "unapproved or unvalued market item: " + item)
        fields(price, ("unit_minor", "observed_player_minor"))
        buy = integer(price["unit_minor"], 1, 1000000)
        observed = integer(price["observed_player_minor"], 1, 1000000)
        require(buy > observed and buy > values[item], "purchase not strictly above reference and potential: " + item)
        rows.append(f"{item} {buy} {observed} {values[item]}")
    recipe_hash = hashlib.sha256(recipe_bytes).hexdigest()
    policy_hash = hashlib.sha256(policy_bytes).hexdigest()
    body = ("# certificate-v1 recipe-sha256 " + recipe_hash +
            "\n# policy-sha256 " + policy_hash + "\n" + "\n".join(rows) + "\n").encode("utf-8")
    report = {
        "schema_version": 1,
        "recipe_snapshot_sha256": recipe_hash,
        "candidate_policy_sha256": policy_hash,
        "market_snapshot_sha256": hashlib.sha256(b"system-market-recipe-audit-v1\n" + body).hexdigest(),
        "recipe_count": len(ids),
        "market_item_count": len(rows),
        "result": "certificate-valid-for-supplied-recipes",
        "operator_review_required": True,
        "limitations": "Does not prove snapshot completeness, real player reference prices, delivery or native server behavior."
    }
    return body, report


def read_bounded(path):
    require(path.is_file() and not path.is_symlink(), "input must be a regular nonsymlink file")
    with path.open("rb") as stream:
        raw = stream.read(MAX_JSON + 1)
    require(len(raw) <= MAX_JSON, "input file exceeds maximum")
    return raw


def self_test():
    values = dict(RECYCLE)
    values["minecraft:iron_block"] = 5625
    values["minecraft:bread"] = 225
    recipe = {"recipes": [
        {"id": "test:iron_pack", "inputs": {"minecraft:iron_ingot": 9}, "outputs": {"minecraft:iron_block": 1}},
        {"id": "test:iron_unpack", "inputs": {"minecraft:iron_block": 1}, "outputs": {"minecraft:iron_ingot": 9}},
        {"id": "test:bread", "inputs": {"minecraft:wheat": 3}, "outputs": {"minecraft:bread": 1}}
    ]}
    policy = {"potential_minor": values, "market": {"minecraft:iron_ingot": {"unit_minor": 800, "observed_player_minor": 700}}}
    encode = lambda x: json.dumps(x, sort_keys=True).encode()
    body, report = audit(encode(recipe), encode(policy))
    require(b"minecraft:iron_ingot 800 700 625" in body and report["recipe_count"] == 3, "valid certificate")
    def rejected(r, p):
        try:
            audit(encode(r), encode(p))
        except ValueError:
            return
        raise AssertionError("invalid certificate passed")
    recipe["recipes"][1]["outputs"]["minecraft:iron_ingot"] = 10
    rejected(recipe, policy)
    recipe["recipes"][1]["outputs"]["minecraft:iron_ingot"] = 9
    policy["market"]["minecraft:iron_ingot"]["unit_minor"] = 625
    rejected(recipe, policy)
    policy["market"]["minecraft:iron_ingot"]["unit_minor"] = 800
    values["minecraft:iron_ingot"] = 624
    rejected(recipe, policy)
    values["minecraft:iron_ingot"] = 625
    recipe["recipes"].append(recipe["recipes"][0])
    rejected(recipe, policy)
    recipe["recipes"].pop()
    try:
        parse(b'{"a":1,"a":2}')
    except ValueError:
        pass
    else:
        raise AssertionError("duplicate key accepted")
    print("Market recipe certificate: 6 groups passed")


def main():
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("--self-test", action="store_true")
    cli.add_argument("--recipes", type=Path)
    cli.add_argument("--policy", type=Path)
    cli.add_argument("--out", type=Path)
    cli.add_argument("--report", type=Path)
    args = cli.parse_args()
    if args.self_test:
        self_test()
        return
    require(all((args.recipes, args.policy, args.out, args.report)), "all four paths required")
    require(len({p.resolve() for p in (args.recipes, args.policy, args.out, args.report)}) == 4,
            "input and output paths must be distinct")
    require(not args.out.exists() and not args.report.exists(), "refusing to overwrite existing files")
    body, report = audit(read_bounded(args.recipes), read_bounded(args.policy))
    with args.report.open("x", encoding="utf-8") as stream:
        json.dump(report, stream, ensure_ascii=False, indent=2)
        stream.write("\n")
    with args.out.open("xb") as stream:
        stream.write(body)
    print("Certificate valid for supplied recipes; operator approval and actual delivery verification required.")


if __name__ == "__main__":
    try:
        main()
    except (ValueError, OSError, RecursionError) as exc:
        print("Audit refused: " + str(exc), file=sys.stderr)
        sys.exit(1)
