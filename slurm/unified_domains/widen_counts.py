"""Widen count and heap index types in the isolated MM calibration build."""

import sys
from pathlib import Path


def replace(path, edits):
    original = path.read_text()
    updated = original
    for before, after, expected_count in edits:
        if updated.count(before) != expected_count:
            raise ValueError(f"Unexpected source for {path.name}: {before}")
        updated = updated.replace(before, after)
    path.write_text(updated)


source = Path(sys.argv[1])
# Older checkouts look up a child ID even for a state absent from the queue.
# Match the cluster's MM implementation in the isolated copy.
mm = source / "MM.h"
if "\n\t\tauto &childData = current.Lookup(childID);" in mm.read_text():
    replace(mm, [
        ("\n\t\tauto &childData = current.Lookup(childID);", "", 1),
        ("case kClosedList: // ignore\n", "case kClosedList: // ignore\n\t\t\t{\n"
         "\t\t\t\tauto &childData = current.Lookup(childID);\n", 1),
        ("case kOpenList: // update cost if needed\n\t\t\t{",
         "}\n\t\t\tcase kOpenList: // update cost if needed\n\t\t\t{\n"
         "\t\t\t\tauto &childData = current.Lookup(childID);", 1),
    ])
replace(source / "MM.h", [
    ("const int GetNumForwardItems()", "size_t GetNumForwardItems()", 1),
    ("const int GetNumBackwardItems()", "size_t GetNumBackwardItems()", 1),
    ("std::unordered_map<std::pair<double, double>, int>",
     "std::unordered_map<std::pair<double, double>, int64_t>", 5),
    ('h: %1.1f count: %d\\n", ignore', 'h: %1.1f count: %" PRId64 "\\n", ignore', 1),
])
replace(source / "AStarOpenClosed.h", [
    ("int x = 0; x < theHeap.size()", "size_t x = 0; x < theHeap.size()", 1),
    ("GetOpenItem(unsigned int which)", "GetOpenItem(uint64_t which)", 1),
    ("int parent = (index-1)/2", "uint64_t parent = (index-1)/2", 1),
    ("unsigned int tmp = theHeap", "uint64_t tmp = theHeap", 2),
    ("unsigned int child1 = index*2+1", "uint64_t child1 = index*2+1", 1),
    ("unsigned int child2 = index*2+2", "uint64_t child2 = index*2+2", 1),
    ("int which;", "uint64_t which;", 1),
    ("unsigned int count = theHeap.size()", "uint64_t count = theHeap.size()", 1),
])
