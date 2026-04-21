# BGP Simulator

This project is a C++ BGP routing simulator for a CAIDA-style AS relationship graph. It reads the topology, applies ROV to selected ASNs, computes final routes under valley-free policy, and writes the resulting local RIBs to CSV.

The current branch is materially faster than `main`. The CLI entrypoint already uses the optimized execution path, so the normal way to run the simulator is also the fast way to run it.

## Build

Requirements:

- `g++` with C++23 support
- `make`
- `bash` for the comparison script

Build the optimized binary:

```bash
make release
```

The release build currently uses:

- `-O3`
- `-ffast-math`
- `-march=native`
- `-mtune=native`
- `-flto`
- `-fno-rtti`
- `-DNDEBUG`

Useful targets:

```bash
make release
make debug
make test
make clean
make rebuild
```

## Run

Supported CLI forms:

```bash
./simulator <dataset_dir> [output_csv]
./simulator <graph_file> <anns.csv> <rov_asns.csv> [output_csv]
```

If `output_csv` is omitted, the simulator writes to `ribs.csv`.

Examples:

```bash
./simulator "bench/prefix" prefix_output.csv
./simulator graph.txt anns.csv rov_asns.csv output.csv
```

If you pass a dataset directory, the simulator automatically uses:

- the newest `CAIDAASGraphCollector_*.txt` file in that directory
- `anns.csv`
- `rov_asns.csv`

For timing output during profiling:

```bash
SIMULATOR_TIMING=1 ./simulator "bench/prefix" prefix_output.csv
```

## Verify Output

```bash
bash "bench/compare_output.sh" "bench/prefix/ribs.csv" prefix_output.csv
```

Run the regression suite with:

```bash
make test
```

## Input Formats

### Graph File

The graph parser accepts either whitespace-delimited lines:

```text
1 2 -1
3 4 0
```

or CAIDA pipe-delimited lines:

```text
1|2|-1|bgp
3|4|0|bgp
```

Relationship values:

- `-1`: provider to customer
- `0`: peer to peer

Lines starting with `#` are ignored.

### Announcements CSV

Accepted headers:

```csv
seed_asn,prefix,rov_invalid
```

or:

```csv
asn,prefix,rov_invalid
```

Accepted boolean values for `rov_invalid`:

- `True`
- `False`
- `true`
- `false`
- `1`
- `0`

### ROV ASN File

This file contains one ASN per line. Each listed ASN is treated as ROV-enabled and drops invalid announcements.

## Output

The simulator writes:

```csv
asn,prefix,as_path
```

Single-element paths intentionally keep the trailing comma to match the benchmark files.

## Implemented Speed Optimizations

These are the speed optimizations present in this branch relative to `main`, and they reflect the current code.

### 1. Faster release build configuration

The recommended build is `make release`, which enables `-O3`, link-time optimization, native CPU tuning, and removes debug-only overhead.

### 2. Direct ASN index in the graph

The graph keeps both:

- the normal `unordered_map<int, std::unique_ptr<AS>>`
- a dense `directAsnIndex` table for fast ASN-to-node lookup

This avoids repeated hash-table lookups in graph construction and setup.

### 3. Lighter AS adjacency representation

Compared to `main`, AS adjacency lists now store raw `AS*` pointers instead of `shared_ptr` and `weak_ptr` wrappers. That removes reference-counting overhead and reduces pointer indirection in hot traversal code.

### 4. Parse-first, build-second graph loading

The graph file is parsed into compact provider/customer and peer edge arrays first, and the graph object is built afterward in a dedicated pass. This avoids mutating the full graph object on every parsed line.

### 5. Memory-mapped graph parsing

Large graph files are read with `mmap` instead of line-by-line stream parsing, which reduces input overhead.

### 6. Parallel graph parsing

For large enough inputs, the parser splits the mapped file into chunks and parses those chunks on multiple worker threads before merging the edge vectors.

### 7. Pre-sized graph construction

While building from parsed edges, the code counts provider, customer, and peer degrees first and then reserves the final adjacency capacity for each AS before wiring neighbors. That cuts down on vector growth and copying.

### 8. Prefix interning

Prefixes are interned once into compact `PrefixId` integers. The hot routing logic works on prefix IDs instead of repeated string hashing and string comparison.

### 9. Vector-based routing tables

The BGP policy stores local RIB state and receive queues in vectors indexed by `PrefixId`, using small presence markers instead of map-heavy lookups in the hot path.

### 10. Active-prefix tracking

The policy only processes prefixes that actually have received work queued, instead of rescanning every prefix on every pass.

### 11. Dirty-prefix export lists

The policy tracks which prefixes became exportable and only re-exports those changed prefixes to providers, peers, and customers.

### 12. Epoch-mark deduplication

Per-prefix epoch marks prevent the same prefix from being queued repeatedly within the same export phase. That removes duplicated propagation work without needing expensive clears of large mark arrays.

### 13. Pre-reserved policy storage

Once the graph knows the total prefix count, each node reserves policy storage up front to reduce repeated allocations during route installation and propagation.

### 14. Shared AS-path storage in the object-model path

Announcements share `PathData` with manual reference counting, so route exports do not always duplicate the full AS path. A new path is allocated only when a node installs and extends a route.

### 15. Optimized hierarchy construction

Hierarchy/rank building uses dense node indices and a queue-based bottom-up pass over customer counts. That is cheaper than repeated pointer-heavy graph walks.

### 16. Parallel work on node batches

Several graph phases use worker threads over batches of nodes, including topology finalization, policy storage reservation, and parts of the object-model propagation path.

### 17. Separate dense fast simulation path

The CLI now calls `Simulator::runFast`, which bypasses the older generic propagation pipeline for the main execution path.

### 18. Dense integer-based simulation state

The fast path converts the graph into dense node arrays and dense rank arrays, then computes routes using integer node IDs and compact per-prefix route tables instead of object-heavy lookups.

### 19. Prefix-level simulation parallelism

The fast simulator distributes independent prefixes across worker threads, which is a good fit because each prefix can be computed separately once the topology is built.

### 20. Reused peer-phase snapshot buffer

The fast simulator takes the pre-peer route snapshot with a bulk `memcpy` into a reusable buffer instead of rebuilding that state structure expensively per comparison.

### 21. Precomputed output metadata

Before writing CSV, the fast path precomputes ASN text encodings, prefix fragments, path text lengths, and byte-size estimates so the writer avoids repeated formatting work.

### 22. Memory-mapped CSV output

The fast CSV writer pre-sizes the output file, memory-maps it, and writes directly into the mapped buffer instead of relying on slower stream formatting.

### 23. Parallel CSV formatting

CSV output is split into independent prefix ranges and formatted by multiple worker threads after byte ranges are estimated up front.

### 24. Faster integer formatting

Hot output code uses `std::to_chars` instead of stream formatting for integer conversion.

## Optimization Ideas For Next Iteration

These are concrete next steps that should be evaluated after measuring with `SIMULATOR_TIMING=1`.

### 1. Avoid per-install path-vector copies in `BGP::processReceived`

The object-model path still copies `bestCandidate->as_path->path` into a new `std::vector<int>` before appending the local ASN. A path representation based on parent links, like the dense fast path already uses, would remove that copy from the install path.

### 2. Intern announcement prefixes while loading `anns.csv`

Announcements currently keep prefixes as strings until seeding. Interning them earlier would reduce temporary string allocation and repeated hash work during graph seeding.

### 3. Replace `std::vector<Announcement>` receive queues with a flatter queue layout

The current receive queue is one vector per prefix. A flatter arena-style queue or small-buffer queue could reduce allocator churn when many announcements arrive for the same prefix.

### 4. Pool `PathData` allocations

Shared path storage still allocates each new `PathData` individually with `new`. A pool allocator or monotonic arena would likely reduce allocation overhead and fragmentation.

### 5. Remove remaining hash lookups from CSV row discovery

The fast path is already dense, but the legacy `dumpCSV` path still gathers rows through the object model. If that path still matters, it should iterate a stable dense node array instead of the unordered-map node container.

### 6. Compress dense route fields

The fast route structure could likely use narrower integer types for relationship, validity, and some path metadata. That would improve cache density if benchmarks are route-table-bound.

### 7. Add prefix-count and graph-size thresholds for each threaded phase

Threading is already used in several places, but the thresholds are static. Tuning or auto-tuning those thresholds per phase could avoid cases where thread startup costs dominate smaller runs.

### 8. Benchmark a CSR-style topology layout

The dense fast path still stores neighbor lists as one vector per node. A compressed sparse row layout could improve memory locality during large scans over providers, customers, and peers.
