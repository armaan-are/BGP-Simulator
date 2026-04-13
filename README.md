# BGP Simulator

This project is a C++ BGP routing simulator for a CAIDA-style AS relationship graph. It reads the AS topology, applies ROV to selected ASNs, propagates announcements under valley-free routing, and writes the final local RIBs to CSV.

Speed is the main focus of this project. The normal build instructions below compile the optimized release version of the simulator, not the slower debug version.

## Build Instructions

Requirements:

- `g++` with C++23 support
- `make`
- `bash` for the provided comparison script

Build the fast optimized executable:

```bash
make release
```

This uses:

- `-O3` for aggressive compiler optimization
- `-flto` for whole-program optimization at link time
- `-fno-rtti` because the simulator no longer relies on RTTI in the release path
- `-DNDEBUG` to remove debug-only overhead

Useful build commands:

```bash
make release   # fast build for actual runs
make debug     # slower debug build
make test      # builds and runs the test suite
make clean     # removes build artifacts
make rebuild   # clean + release build
```

If the goal is performance, use `make release`.

## How To Run

The executable is:

```bash
./simulator
```

Supported command forms:

```bash
./simulator <dataset_dir> [output_csv]
./simulator <graph_file> <anns.csv> <rov_asns.csv> [output_csv]
```

If `output_csv` is omitted, the program writes to `ribs.csv`.

## Fast Start

Build the optimized simulator and run one of the provided datasets:

```bash
make release
./simulator "bench 2/prefix" prefix_output.csv
```

Compare your output to the expected answer:

```bash
bash "bench 2/compare_output.sh" "bench 2/prefix/ribs.csv" prefix_output.csv
```

## Input Formats

### 1. Graph File

The graph parser accepts either whitespace-separated lines:

```text
1 2 -1
3 4 0
```

or CAIDA pipe-delimited lines:

```text
1|2|-1|bgp
3|4|0|bgp
```

Relationship meanings:

- `-1`: provider to customer
- `0`: peer to peer

Comment lines beginning with `#` are ignored.

### 2. Announcements CSV

Expected columns:

```csv
seed_asn,prefix,rov_invalid
```

Example:

```csv
seed_asn,prefix,rov_invalid
25,1.2.0.0/16,True
27,1.2.0.0/16,False
```

Accepted boolean values:

- `True`
- `False`
- `true`
- `false`
- `1`
- `0`

The loader accepts either `seed_asn,prefix,rov_invalid` or `asn,prefix,rov_invalid`.

### 3. ROV ASN File

This file contains one ASN per line:

```text
174
43
68
27
```

Each listed ASN deploys ROV and drops invalid announcements.

## Output

The simulator writes a CSV with these columns:

- `asn`
- `prefix`
- `as_path`

Example:

```text
1,1.2.0.0/16,"(1, 11537, 10886, 27)"
25,1.2.3.0/24,"(25,)"
```

Single-element paths intentionally keep the trailing comma so the format matches the benchmark files.

## Speed Optimizations

This section documents the speed-focused design choices in the code, in line with the assignment requirement.

### 1. Release build by default for real runs

The fast build uses:

- `-O3`
- `-flto`
- `-fno-rtti`
- `-DNDEBUG`

This matters because the compiler can inline more code, simplify branches, and remove debug-related overhead. For performance testing, this is the build that should be used.

### 2. Dense prefix IDs instead of repeated string lookups

Prefixes are converted from strings such as `1.2.0.0/16` into compact numeric IDs.

Why this is faster:

- comparisons on integers are cheaper than repeated string operations
- vectors indexed by prefix ID are faster than maps keyed by full prefix strings
- the code avoids re-hashing long prefix strings during propagation

### 3. Vector-based route storage

The routing data structures use vectors heavily instead of slower general-purpose map structures in the hot path.

Why this is faster:

- vectors are cache-friendly
- direct index access is very cheap
- the propagation loop does less pointer chasing and less hashing

### 4. A separate fast simulation path

The simulator has a fast route computation path in `Simulator::runFast`.

What it does:

- builds a dense internal representation of the graph
- uses integer node indices instead of repeatedly looking up ASNs in hash maps
- computes final routes in a tight, optimized pass

Why this is faster:

- less dynamic object overhead during propagation
- fewer hash table lookups in inner loops
- simpler memory access patterns

### 5. Dense graph representation for the hot loop

Before the fast run starts, the graph is converted into compact arrays of:

- providers
- customers
- peers
- node metadata

Why this is faster:

- the simulation loop can work with compact integer-based neighbor lists
- this reduces repeated work and improves cache locality

### 6. Shared AS-path storage

Announcements share path storage through reference-counted `PathData`.

Why this is faster:

- exporting a route does not always require copying the full AS path
- path copies are reduced
- memory usage and allocation pressure are lower

### 7. Parallel work limited to the assignment hardware target

The assignment says the code should use no more than 2 CPUs. The simulator follows that limit.

Places where parallelism is used:

- node processing in graph propagation
- per-prefix work in the fast simulator
- CSV output generation

Why this is faster:

- large datasets can use both allowed CPUs
- output generation and route computation finish sooner
- the code stays within the assignment’s stated CPU limit

### 8. Faster dataset ingestion

The announcement and ROV loaders now use direct token scanning plus `std::from_chars` instead of `stringstream` and `stoi`.

Why this is faster:

- fewer temporary allocations during parsing
- no locale-heavy stream formatting work
- lower overhead on large input files

### 9. Deduplicated graph adjacency lists

After the graph is built, each AS deduplicates its provider, customer, and peer lists once.

Why this is faster:

- later propagation does not waste time on repeated duplicate edges
- cycle detection and traversal touch fewer adjacency entries
- the graph structure stays cleaner for debugging and output generation

### 10. Faster ROV detection and leaner fast-path setup

The dense simulator now checks a stored `AS::rovEnabled` flag instead of using `dynamic_cast`, and it skips a few precomputed arrays that were not needed by the final output path.

Why this is faster:

- less work when building the dense simulation model
- no RTTI/type-check overhead in the hot setup path
- smaller temporary state during CLI runs

### 11. Precomputed bloom fingerprints for AS-path loop checks

The fast simulator keeps a compact bloom fingerprint on each route and now precomputes the per-AS bloom bits once when building the dense graph.

Why this is faster:

- the hot loop no longer re-hashes the same ASN for every candidate route
- most loop checks are rejected with a few bit tests
- exact path walks only happen on bloom-filter hits

### 12. Seed-aware prefix setup and larger path-link reservation

The fast simulator no longer rescans every AS to rediscover origin routes for each prefix. It builds a small seed list per prefix once, then starts each prefix from that list. It also reserves more `PathLink` capacity up front for the three propagation phases.

Why this is faster:

- less repeated route lookup work at prefix start
- lower allocation pressure in per-prefix path storage
- better fit for the benchmark shape, where the number of prefixes is tiny and the graph is large

### 13. Removed redundant AS-path loop checks from the specialized fast engine

The CLI fast path already operates on a provider/customer DAG after cycle detection and models peers as exactly one propagation hop before the downward pass. Under those constraints, it cannot synthesize an AS-path loop, so it no longer spends time checking for one in the dense simulator.

Why this is faster:

- removes exact path walks from the hot route-selection loops
- eliminates the bloom-filter bookkeeping that only existed to support those checks
- shrinks the fast-route state that gets copied during peer-phase snapshots

This optimization is limited to the specialized CLI fast path in `runFast`. The general BGP policy path still keeps explicit AS-path loop rejection, which is what the correctness tests exercise directly.

### 8. Buffered CSV writing

Output is written through large string buffers instead of writing tiny pieces to disk one by one.

Why this is faster:

- fewer system calls
- less overhead from many small writes
- better throughput when dumping large routing tables

The specialized CLI fast path also preallocates the output file size before streaming the CSV. That removes most of the first-run penalty from creating a brand-new large output file, so the first run and later runs stay much closer together.

It also writes each completed worker chunk directly to the output file instead of copying the whole generated CSV through an extra aggregation buffer first.

The current fast path goes one step further on large runs: it computes exact byte ranges, memory-maps the preallocated output file, and has workers serialize directly into their assigned slices. The dense simulator also stores temporary dense indices directly on each `AS`, which trims setup work before propagation starts.

### 9. Dense-prefix scan optimization for small prefix counts

When the number of prefixes is small enough, the CSV dump uses a dense scan path.

Why this is faster:

- it avoids extra bookkeeping and sorting overhead
- for small prefix counts, a simple indexed scan is cheaper

### 10. Work only on active prefixes when the prefix set is large

When the prefix space is larger, the code switches to iterating only the prefixes that are actually active for each AS.

Why this is faster:

- it avoids scanning large empty spaces
- big runs do less unnecessary work

### 11. Pre-reserving storage

The simulator reserves policy storage after loading prefixes.

Why this is faster:

- fewer reallocations
- fewer repeated memory growth operations
- more stable performance on larger datasets

### 12. Cycle detection before simulation

The graph checks for provider/customer cycles before the main simulation starts.

Why this helps performance and correctness:

- invalid input is rejected early
- wasted simulation time on bad data is avoided
- the program fails fast instead of doing expensive work first

## Design Notes

The project is organized so that the main simulator flow is clear:

- `DatasetLoader` resolves input files and loads announcements / ROV ASNs
- `Parser` builds the AS relationship graph
- `Graph` stores topology and graph operations
- `BGP` and `ROV` store routing policy behavior
- `Simulator` builds the graph, runs the fast propagation path, and writes output

This keeps the code readable while still allowing the performance-critical parts to be optimized heavily.

## Tests

Run the full test suite with:

```bash
make test
```

The tests cover:

- graph construction
- parser behavior
- flattening and rank assignment
- propagation up / across / down
- conflict handling
- loop rejection
- ROV behavior
- end-to-end regression checks against the provided datasets

Note: `make test` builds the test runner with debug-oriented flags. That is fine for correctness testing, but for speed runs the correct build is still `make release`.

## Verified Commands

These commands are valid in this repository:

```bash
make release
make test
./simulator "bench 2/prefix" prefix_output.csv
./simulator "bench 2/subprefix" subprefix_output.csv
./simulator "bench 2/many" many_output.csv
bash "bench 2/compare_output.sh" "bench 2/prefix/ribs.csv" prefix_output.csv
```

## Notes

- The benchmark datasets are under `bench 2/`.
- The program exits with an error if it detects a provider/customer cycle.
- For actual performance runs, use `make release`, not `make debug`.
