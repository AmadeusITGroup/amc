#!/usr/bin/env python3
"""Verify tools/gdb/amc_printers.py against test/gdb_printers_test."""

import os
import re
import subprocess
import sys


VARIABLES = [
    "emptyMap",
    "emptySet",
    "emptyFlatMap",
    "emptyFlatSet",
    "emptySmallMap",
    "emptySmallSet",
    "singleMap",
    "clearedMap",
    "clearedFlatMap",
    "denseMapWithHoles",
    "stringMap",
    "byteSetAlignedAlive",
    "byteSetU16AlignedAlive",
    "smallSizeTypeSet",
    "flatMap",
    "flatSet",
    "smallMapInline",
    "smallMapInlineFull",
    "smallMapHeap",
    "smallMapBackInline",
    "smallStringMapInline",
    "smallSetInline",
    "smallSetHeap",
    "nestedMap",
    "flatNonStandardLayout",
    "flatMapMultiChunk",
    "denseMapMultiChunk",
    "constRefMap",
    "itDenseMap",
    "itDenseMapEnd",
    "itDenseSet",
    "itFlatMap",
    "itFlatMapEnd",
    "itFlatSet",
    "itFlatSetEnd",
    "itSmallInline",
    "itFlatMapIncEnd",
    "itFlatSetIncEnd",
    "itFlatMultiIncEnd",
    "itConstDenseMap",
    "itNestedMap",
    "itFlatNonStandardLayout",
    "nestedInsertReturn",
    "emptyVector",
    "intVector",
    "stringVector",
    "emptySmallVector",
    "smallVectorInline",
    "smallVectorHeap",
    "smallVectorBackInline",
    "charVector",
    "fixedVector",
    "emptyFixedVector",
    "inplaceVector",
    "nestedVector",
    "largeVector",
    "emptySortedSet",
    "sortedSet",
    "sortedStringSet",
    "sortedSetInline",
    "sortedSetStdVector",
    "emptyInlineSet",
    "inlineSet",
    "largeSet",
    "largeFlatSet",
    "inlineStringSet",
    "backInlineSet",
    "itInlineSet",
    "itLargeSet",
    "emptyNode",
    "setNode",
    "stringNode",
    "hashSetNode",
    "mapNode",
    "emptyMapNode",
]


def run_gdb(gdb_bin, printers_py, test_bin):
    cmds = [
        "set pagination off",
        "set width 0",
        "set print elements 0",
        "set print repeats 0",
        f"source {printers_py}",
        "echo ===PRINTERS_BEGIN===\\n",
        "info pretty-printer",
        "echo ===PRINTERS_END===\\n",
        "break amc_gdb_test_breakpoint",
        "run",
        "up",
    ]
    for var in VARIABLES:
        cmds.append(f"echo ===VAR:{var}===\\n")
        cmds.append(f"print {var}")
    # Also verify GDB truncation ('set print elements 6' = 3 key/value pairs for maps) works lazily.
    cmds.append("set print elements 6")
    cmds.append("echo ===TRUNC_FLAT===\\n")
    cmds.append("print flatMapMultiChunk")
    cmds.append("echo ===TRUNC_DENSE===\\n")
    cmds.append("print denseMapMultiChunk")
    cmds.append("echo ===TRUNC_VECTOR===\\n")
    cmds.append("print largeVector")
    cmds.append("echo ===PREFIX_CHECK===\\n")
    cmds.append(
        "python "
        "assert _template_prefix('amc::HashTable<int, int>') == 'amc::HashTable'; "
        "assert _HASH_TABLE_PREFIX_RE.match(_template_prefix('amc::hv2::HashTable<int, int>')); "
        "assert _template_prefix('amc::HashTable<int, int>::Placement') is None; "
        "assert _template_prefix('amc::HashTable<int, int>::HashedKey<int>') is None; "
        "assert _HASH_ITER_PREFIX_RE.match(_template_prefix('amc::hv2::hash_details::HashIterator<int>')); "
        "assert _VECTOR_PREFIX_RE.match(_template_prefix('amc::Vector<int, int, int, int, 0>')); "
        "assert not _VECTOR_PREFIX_RE.match(_template_prefix('amc::vec::SmallVectorBase<int, int, int>')); "
        "assert _FLAT_SET_PREFIX_RE.match(_template_prefix('amc::FlatSet<int>')); "
        "assert _template_prefix('amc::FlatSet<int>::CompareHolder<int>') is None; "
        "assert _SMALL_SET_PREFIX_RE.match(_template_prefix('amc::SmallSet<int, 4>')); "
        "assert _SMALL_SET_ITER_PREFIX_RE.match(_template_prefix('amc::SmallSetIterator<int, int>')); "
        "assert _NODE_HANDLE_PREFIX_RE.match(_template_prefix('amc::set_details::NodeHandle<int, int>')); "
        "print('PREFIX_OK')"
    )
    cmds.append("echo ===DONE===\\n")
    cmds.append("quit")

    args = [gdb_bin, "-nx", "-batch"]
    for cmd in cmds:
        args.extend(["-ex", cmd])
    args.append(test_bin)

    env = os.environ.copy()
    # LeakSanitizer uses ptrace, which conflicts with GDB attaching to the inferior.
    asan_opts = env.get("ASAN_OPTIONS", "")
    if "detect_leaks=" not in asan_opts:
        env["ASAN_OPTIONS"] = (asan_opts + ":" if asan_opts else "") + "detect_leaks=0"

    proc = subprocess.run(args, capture_output=True, text=True, env=env, check=False)
    if proc.returncode != 0:
        sys.stderr.write(f"GDB exited with code {proc.returncode}\n")
        sys.stderr.write("--- stdout ---\n" + proc.stdout + "\n")
        sys.stderr.write("--- stderr ---\n" + proc.stderr + "\n")
        sys.exit(1)
    return proc.stdout


def parse_outputs(stdout):
    m = re.search(r"===PRINTERS_BEGIN===\n(.*?)===PRINTERS_END===", stdout, re.S)
    if not m:
        raise AssertionError(f"Missing pretty-printer listing in GDB output:\n{stdout}")
    printers_info = m.group(1)

    values = {}
    for i, var in enumerate(VARIABLES):
        start_marker = f"===VAR:{var}===\n"
        end_marker = (
            f"===VAR:{VARIABLES[i + 1]}===\n"
            if i + 1 < len(VARIABLES)
            else "===TRUNC_FLAT===\n"
        )
        start = stdout.find(start_marker)
        end = stdout.find(end_marker, start if start >= 0 else 0)
        if start < 0 or end < 0:
            raise AssertionError(f"Missing output for {var} in GDB output:\n{stdout}")
        raw = stdout[start + len(start_marker) : end].strip()
        # Strip leading "$N = " from GDB's print output.
        raw = re.sub(r"^\$\d+\s*=\s*", "", raw)
        values[var] = raw

    for tag, next_tag in [
        ("TRUNC_FLAT", "TRUNC_DENSE"),
        ("TRUNC_DENSE", "TRUNC_VECTOR"),
        ("TRUNC_VECTOR", "PREFIX_CHECK"),
        ("PREFIX_CHECK", "DONE"),
    ]:
        s_mark = f"==={tag}===\n"
        e_mark = f"==={next_tag}===\n" if next_tag != "DONE" else "===DONE==="
        start = stdout.find(s_mark)
        end = stdout.find(e_mark, start if start >= 0 else 0)
        if start < 0 or end < 0:
            raise AssertionError(f"Missing output for {tag} in GDB output:\n{stdout}")
        raw = stdout[start + len(s_mark) : end].strip()
        values[tag] = re.sub(r"^\$\d+\s*=\s*", "", raw)

    return printers_info, values


def check_exact(values, var, expected):
    actual = values[var]
    if actual != expected:
        raise AssertionError(
            f"Mismatch for {var}:\n  expected: {expected}\n  actual:   {actual}"
        )


def parse_map_entries(printed, expected_prefix):
    if not printed.startswith(expected_prefix + " = {") or not printed.endswith("}"):
        raise AssertionError(
            f"Unexpected map format:\n  expected prefix: {expected_prefix} = {{...}}\n  actual:          {printed[:200]}"
        )
    body = printed[len(expected_prefix) + 4 : -1]
    entries = {}
    for item in body.split(", "):
        m = re.fullmatch(r"\[(-?\d+)\] = (-?\d+)", item)
        if not m:
            raise AssertionError(f"Unexpected map entry {item!r} in {printed[:200]}")
        k, v = int(m.group(1)), int(m.group(2))
        if k in entries:
            raise AssertionError(f"Duplicate key {k} in {printed[:200]}")
        entries[k] = v
    return entries


def parse_set_entries(printed, expected_prefix):
    if not printed.startswith(expected_prefix + " = {") or not printed.endswith("}"):
        raise AssertionError(
            f"Unexpected set format:\n  expected prefix: {expected_prefix} = {{...}}\n  actual:          {printed[:200]}"
        )
    body = printed[len(expected_prefix) + 4 : -1]
    entries = [int(item) for item in body.split(", ")]
    if len(entries) != len(set(entries)):
        raise AssertionError(f"Duplicate elements in {printed[:200]}")
    return set(entries)


def main():
    if len(sys.argv) != 4:
        sys.stderr.write(
            f"Usage: {sys.argv[0]} <gdb> <amc_printers.py> <gdb_printers_test>\n"
        )
        sys.exit(2)

    gdb_bin, printers_py, test_bin = sys.argv[1:4]
    stdout = run_gdb(gdb_bin, printers_py, test_bin)
    printers_info, values = parse_outputs(stdout)

    if "amc" not in printers_info or "HashTable" not in printers_info or "HashIterator" not in printers_info:
        raise AssertionError(f"amc pretty-printers not registered:\n{printers_info}")
    for name in ("Vector", "FlatSet", "SmallSet", "SmallSetIterator", "NodeHandle", "MapNodeHandle"):
        if name not in printers_info:
            raise AssertionError(f"amc pretty-printer {name} not registered:\n{printers_info}")

    # Empty tables.
    check_exact(values, "emptyMap", "amc::HashMap with 0 elements")
    check_exact(values, "emptySet", "amc::HashSet with 0 elements")
    check_exact(values, "emptyFlatMap", "amc::FlatHashMap with 0 elements")
    check_exact(values, "emptyFlatSet", "amc::FlatHashSet with 0 elements")
    check_exact(values, "emptySmallMap", "amc::SmallHashMap with 0 elements")
    check_exact(values, "emptySmallSet", "amc::SmallHashSet with 0 elements")

    # Dense maps and sets (deterministic insertion order).
    check_exact(values, "singleMap", "amc::HashMap with 1 element = {[7] = 70}")
    check_exact(values, "clearedMap", "amc::HashMap with 0 elements")
    check_exact(values, "clearedFlatMap", "amc::FlatHashMap with 0 elements")
    check_exact(
        values,
        "denseMapWithHoles",
        "amc::HashMap with 2 elements = {[2] = 20, [4] = 40}",
    )
    check_exact(
        values,
        "stringMap",
        'amc::HashMap with 2 elements = {["alpha"] = 1, ["gamma"] = 3}',
    )
    # uint8_t is printed as e.g. "20 '\024'" by GDB; check header and integer values.
    for var, expected_nums in [
        ("byteSetAlignedAlive", [20, 40]),
        ("byteSetU16AlignedAlive", [5, 25]),
    ]:
        actual_bytes = values[var]
        if (
            not actual_bytes.startswith("amc::HashSet with 2 elements = {")
            or not actual_bytes.endswith("}")
        ):
            raise AssertionError(f"Unexpected {var}: {actual_bytes}")
        byte_nums = [
            int(m.group(1)) for m in re.finditer(r"(\d+)\s+'[^']*'", actual_bytes)
        ]
        if byte_nums != expected_nums:
            raise AssertionError(f"Unexpected {var} elements: {actual_bytes}")

    check_exact(
        values,
        "smallSizeTypeSet",
        "amc::HashSet with 2 elements = {100, 300}",
    )

    # Flat tables (unspecified iteration order: check header + element set).
    flat_map_entries = parse_map_entries(
        values["flatMap"], "amc::FlatHashMap with 3 elements"
    )
    if flat_map_entries != {10: 100, 30: 300, 40: 400}:
        raise AssertionError(f"Unexpected flatMap entries: {flat_map_entries}")

    flat_set_entries = parse_set_entries(
        values["flatSet"], "amc::FlatHashSet with 3 elements"
    )
    if flat_set_entries != {5, 25, 35}:
        raise AssertionError(f"Unexpected flatSet entries: {flat_set_entries}")

    # SmallHashMap / SmallHashSet (inline, full inline, heap, returned to inline, cached-hash inline).
    check_exact(
        values,
        "smallMapInline",
        "amc::SmallHashMap with 2 elements = {[1] = 11, [3] = 33}",
    )
    check_exact(
        values,
        "smallMapInlineFull",
        "amc::SmallHashMap with 4 elements = {[1] = 10, [2] = 20, [3] = 30, [4] = 40}",
    )
    check_exact(
        values,
        "smallMapHeap",
        "amc::SmallHashMap with 4 elements = {[2] = 20, [3] = 30, [5] = 50, [6] = 60}",
    )
    check_exact(
        values,
        "smallMapBackInline",
        "amc::SmallHashMap with 2 elements = {[1] = 100, [6] = 600}",
    )
    check_exact(
        values,
        "smallStringMapInline",
        'amc::SmallHashMap with 2 elements = {["one"] = 1, ["three"] = 3}',
    )
    check_exact(
        values,
        "smallSetInline",
        "amc::SmallHashSet with 2 elements = {7, 9}",
    )
    check_exact(
        values,
        "smallSetHeap",
        "amc::SmallHashSet with 5 elements = {10, 20, 40, 50, 60}",
    )

    # Nested maps.
    check_exact(
        values,
        "nestedMap",
        "amc::HashMap with 2 elements = {"
        "[1] = amc::SmallHashMap with 2 elements = {[10] = 100, [20] = 200}, "
        "[2] = amc::SmallHashMap with 1 element = {[30] = 300}}",
    )

    # Map whose slots have no 'val' member (std::pair<Key, T> not standard layout), like the ones of nestedMap.
    check_exact(
        values,
        "flatNonStandardLayout",
        "amc::FlatHashMap with 1 element = {[2] = {<NonStandardLayoutBase> = {a = 1}, b = 2}}",
    )

    # Multi-chunk tables (> 256 flat groups, > 4096 dense alive bytes).
    flat_multi = parse_map_entries(
        values["flatMapMultiChunk"], "amc::FlatHashMap with 3500 elements"
    )
    expected_flat_multi = {i: i * 2 for i in range(3500)}
    if flat_multi != expected_flat_multi:
        raise AssertionError(
            f"flatMapMultiChunk mismatch: got {len(flat_multi)} entries"
        )

    dense_multi = parse_map_entries(
        values["denseMapMultiChunk"], "amc::HashMap with 2250 elements"
    )
    expected_dense_multi = {i: i + 1 for i in range(1, 4500, 2)}
    if dense_multi != expected_dense_multi:
        raise AssertionError(
            f"denseMapMultiChunk mismatch: got {len(dense_multi)} entries"
        )

    # Const reference (GDB prefixes references with "(type &) @0x...: ").
    actual_ref = values["constRefMap"]
    if not actual_ref.endswith(
        ": amc::HashMap with 2 elements = {[2] = 20, [4] = 40}"
    ):
        raise AssertionError(f"Unexpected constRefMap: {actual_ref}")

    # Iterators.
    check_exact(
        values, "itDenseMap", "amc::HashIterator = {first = 2, second = 20}"
    )
    check_exact(values, "itDenseMapEnd", "amc::HashIterator (end)")
    check_exact(values, "itDenseSet", "amc::HashIterator = {value = 300}")
    check_exact(
        values, "itFlatMap", "amc::HashIterator = {first = 30, second = 300}"
    )
    check_exact(values, "itFlatMapEnd", "amc::HashIterator (end)")
    check_exact(values, "itFlatSet", "amc::HashIterator = {value = 25}")
    check_exact(values, "itFlatSetEnd", "amc::HashIterator (end)")
    check_exact(
        values, "itSmallInline", "amc::HashIterator = {first = 3, second = 33}"
    )

    # Iterators of the flat storage incremented up to end(): their slot is null too, set by the increment which reaches
    # the sentinel group (index of 1 group for flatMap and flatSet, of 512 groups for flatMapMultiChunk).
    for var in ("itFlatMapIncEnd", "itFlatSetIncEnd", "itFlatMultiIncEnd"):
        check_exact(values, var, "amc::HashIterator (end)")

    check_exact(
        values, "itConstDenseMap", "amc::HashIterator = {first = 4, second = 40}"
    )

    # Iterators of maps whose slots have no 'val' member: still maps (first and second).
    check_exact(
        values,
        "itNestedMap",
        "amc::HashIterator = {first = 1, second = amc::SmallHashMap with 2 elements = {[10] = 100, [20] = 200}}",
    )
    check_exact(
        values,
        "itFlatNonStandardLayout",
        "amc::HashIterator = {first = 2, second = {<NonStandardLayoutBase> = {a = 1}, b = 2}}",
    )

    # Nested type of HashTable must NOT match HashTablePrinter (its position field is printed by HashIteratorPrinter).
    actual_nested = values["nestedInsertReturn"]
    if "amc::HashMap with" in actual_nested or "position = amc::HashIterator = {first = 2, second = 20}" not in actual_nested:
        raise AssertionError(f"Unexpected nestedInsertReturn: {actual_nested}")

    # Truncated prints ('set print elements 6': 3 key/value pairs).
    if not values["TRUNC_FLAT"].startswith("amc::FlatHashMap with 3500 elements = {") or "..." not in values["TRUNC_FLAT"]:
        raise AssertionError(f"Unexpected TRUNC_FLAT: {values['TRUNC_FLAT']}")
    if values["TRUNC_DENSE"] not in (
        "amc::HashMap with 2250 elements = {[1] = 2, [3] = 4, [5] = 6...}",
        "amc::HashMap with 2250 elements = {[1] = 2, [3] = 4, [5] = 6, ...}",
    ):
        raise AssertionError(f"Unexpected TRUNC_DENSE: {values['TRUNC_DENSE']}")
    check_exact(values, "PREFIX_CHECK", "PREFIX_OK")

    # Vectors (64-bit capacities). SmallVector: the inline state has no flag, its members are encoded.
    check_exact(values, "emptyVector", "amc::vector with 0 elements, capacity 0")
    check_exact(values, "intVector", "amc::vector with 3 elements, capacity 8 = {1, 2, 3}")
    check_exact(
        values, "stringVector", 'amc::vector with 2 elements, capacity 2 = {"alpha", "beta"}'
    )
    check_exact(
        values, "emptySmallVector", "amc::SmallVector with 0 elements, capacity 4, inline"
    )
    check_exact(
        values,
        "smallVectorInline",
        "amc::SmallVector with 3 elements, capacity 4, inline = {1, 2, 3}",
    )
    check_exact(
        values,
        "smallVectorHeap",
        "amc::SmallVector with 6 elements, capacity 8 = {1, 2, 3, 4, 5, 6}",
    )
    check_exact(
        values,
        "smallVectorBackInline",
        "amc::SmallVector with 2 elements, capacity 4, inline = {1, 2}",
    )
    actual_chars = values["charVector"]
    if not actual_chars.startswith("amc::SmallVector with 3 elements, capacity 8, inline = {"):
        raise AssertionError(f"Unexpected charVector: {actual_chars}")
    char_nums = [int(m.group(1)) for m in re.finditer(r"(\d+)\s+'[^']*'", actual_chars)]
    if char_nums != [97, 98, 99]:
        raise AssertionError(f"Unexpected charVector elements: {actual_chars}")
    check_exact(
        values, "fixedVector", "amc::FixedCapacityVector with 2 elements, capacity 5 = {4, 5}"
    )
    check_exact(
        values, "emptyFixedVector", "amc::FixedCapacityVector with 0 elements, capacity 3"
    )
    check_exact(
        values, "inplaceVector", "amc::inplace_vector with 1 element, capacity 4 = {7}"
    )
    check_exact(
        values,
        "nestedVector",
        "amc::vector with 2 elements, capacity 2 = {"
        "amc::SmallVector with 2 elements, capacity 2, inline = {1, 2}, "
        "amc::SmallVector with 1 element, capacity 2, inline = {3}}",
    )
    large_prefix = "amc::vector with 1000 elements, capacity 1024 = {"
    actual_large = values["largeVector"]
    if not actual_large.startswith(large_prefix) or not actual_large.endswith("}"):
        raise AssertionError(f"Unexpected largeVector: {actual_large[:200]}")
    if [int(item) for item in actual_large[len(large_prefix) : -1].split(", ")] != list(range(1000)):
        raise AssertionError(f"Unexpected largeVector elements: {actual_large[:200]}")
    if values["TRUNC_VECTOR"] not in (
        "amc::vector with 1000 elements, capacity 1024 = {0, 1, 2, 3, 4, 5...}",
        "amc::vector with 1000 elements, capacity 1024 = {0, 1, 2, 3, 4, 5, ...}",
    ):
        raise AssertionError(f"Unexpected TRUNC_VECTOR: {values['TRUNC_VECTOR']}")

    # FlatSet, in amc vectors and in a std::vector.
    check_exact(values, "emptySortedSet", "amc::FlatSet with 0 elements")
    check_exact(values, "sortedSet", "amc::FlatSet with 3 elements = {1, 3, 5}")
    check_exact(
        values, "sortedStringSet", 'amc::FlatSet with 2 elements = {"alpha", "beta"}'
    )
    check_exact(values, "sortedSetInline", "amc::FlatSet with 2 elements = {1, 2}")
    check_exact(values, "sortedSetStdVector", "amc::FlatSet with 2 elements = {8, 9}")

    # SmallSet: inline in insertion order, then in its set (std::set or FlatSet), inline again once emptied.
    check_exact(values, "emptyInlineSet", "amc::SmallSet with 0 elements, inline")
    check_exact(values, "inlineSet", "amc::SmallSet with 3 elements, inline = {3, 1, 2}")
    check_exact(values, "largeSet", "amc::SmallSet with 3 elements = {4, 5, 6}")
    check_exact(values, "largeFlatSet", "amc::SmallSet with 3 elements = {4, 5, 6}")
    check_exact(
        values, "inlineStringSet", 'amc::SmallSet with 1 element, inline = {"one"}'
    )
    check_exact(values, "backInlineSet", "amc::SmallSet with 0 elements, inline")
    check_exact(values, "itInlineSet", "amc::SmallSetIterator (inline) = {value = 1}")
    # the element of an iterator of the std::set is printed by the libstdc++ printer of this iterator
    check_exact(values, "itLargeSet", "amc::SmallSetIterator = {value = 5}")

    # Node handles.
    check_exact(values, "emptyNode", "amc::NodeHandle (empty)")
    check_exact(values, "setNode", "amc::NodeHandle = {value = 10}")
    check_exact(values, "stringNode", 'amc::NodeHandle = {value = "x"}')
    check_exact(values, "hashSetNode", "amc::NodeHandle = {value = 4}")
    check_exact(values, "mapNode", "amc::MapNodeHandle = {key = 1, mapped = 100}")
    check_exact(values, "emptyMapNode", "amc::MapNodeHandle (empty)")

    print("All GDB pretty-printer checks passed.")


if __name__ == "__main__":
    main()
