# BGP Simulator

A C++23 BGP routing simulator for CAIDA-style AS relationship graphs.

It:

- builds an AS graph from CAIDA relationship data
- loads seeded announcements from `anns.csv`
- enables ROV for ASNs listed in `rov_asns.csv`
- computes final valley-free routes
- writes local RIB results to CSV

The current CLI path uses the optimized dense simulator, so the normal way to run the program is already the fast path.

## What Matters For This Project

The assignment in `instructions.txt` effectively constrains the simulator to:

- preserve correct BGP preference ordering: customer > peer > provider
- break ties by shortest AS path, then lowest next-hop ASN
- apply ROV by dropping `rov_invalid=True` announcements at ROV-enabled ASes
- propagate routes up, then across one peer hop, then down
- detect provider/customer cycles and exit cleanly
- stay within 2 CPUs and 8 GB RAM for speed testing
- produce output equivalent to the provided `ribs.csv`

All performance notes in this repo assume those rules stay unchanged.

## Quick Start

Requirements:

- `g++` with C++23 support
- `make`
- `bash`

Build the optimized binary:

```bash
make release
```

Run on a dataset directory:

```bash
./simulator "bench/prefix" prefix_output.csv
```

Verify the output:

```bash
bash compare_output.sh "bench/prefix/ribs.csv" prefix_output.csv
```

Run unit and regression tests:

```bash
make test
make test_many
```

Run the benchmark helper:

```bash
./benchmark.sh
./benchmark.sh prefix
./benchmark.sh many subprefix
```

## CLI

Supported forms:

```bash
./simulator <dataset_dir> [output_csv]
./simulator <graph_file> <anns.csv> <rov_asns.csv> [output_csv]
```

If `output_csv` is omitted, the program writes to `ribs.csv`.

When you pass a dataset directory, the loader automatically uses:

- the newest `CAIDAASGraphCollector_*.txt` file in that directory
- `anns.csv`
- `rov_asns.csv`

Examples:

```bash
./simulator "bench/prefix"
./simulator "bench/prefix" prefix_output.csv
./simulator graph.txt anns.csv rov_asns.csv output.csv
```

## Timing And Benchmarking

Enable timing output with:

```bash
SIMULATOR_TIMING=1 ./simulator "bench/prefix" prefix_output.csv
```

This prints stage timings to `stderr` and total elapsed time to `stdout`.

`benchmark.sh` builds the release binary, runs one or more benchmark datasets, verifies the output, and prints the timing breakdown.

## Build Targets

Useful targets:

```bash
make release
make debug
make test
make test_many
make clean
make rebuild
```

The release build uses:

- `-O3`
- `-ffast-math`
- `-march=native`
- `-mtune=native`
- `-flto`
- `-fno-rtti`
- `-DNDEBUG`

## Input Formats

### Graph File

The parser accepts either whitespace-delimited rows:

```text
1 2 -1
3 4 0
```

or CAIDA pipe-delimited rows:

```text
1|2|-1|bgp
3|4|0|bgp
```

Relationship values:

- `-1`: provider to customer
- `0`: peer to peer

Lines beginning with `#` are ignored.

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

The loader supports both IPv4 and IPv6 prefix strings.

### ROV ASN File

This file contains one ASN per line. Each listed ASN is treated as ROV-enabled.

## Output Format

The simulator writes:

```csv
asn,prefix,as_path
```

Single-element paths intentionally keep the trailing comma so the output remains equivalent to the benchmark files.

## Exit Behavior

The program currently uses:

- exit code `1` for parse or input errors
- exit code `2` for provider/customer cycle detection
- exit code `3` for CLI usage errors

## How The Fast Path Works

At a high level:

1. `DatasetLoader` resolves the graph, announcements, and ROV inputs.
2. `Parser` reads the CAIDA graph, using `mmap` and chunked parsing for large files.
3. `Graph` builds dense ASN lookup structures and computes propagation ranks.
4. `Simulator::runFast` converts the graph into dense node arrays.
5. Each prefix is simulated independently using integer-indexed route tables.
6. Output is pre-sized, memory-mapped, and formatted in parallel.

This separates the correctness-facing object model from the throughput-oriented simulation path.

## Current Performance-Oriented Design Choices

The current code already includes these important speedups:

- release build defaults tuned for optimized native execution
- direct ASN indexing in addition to hashed node lookup
- raw-pointer adjacency lists instead of shared ownership wrappers
- parse-first, build-second graph loading
- memory-mapped graph input
- chunked parallel graph parsing
- degree counting plus adjacency pre-reservation
- prefix interning to compact integer IDs
- vector-based local RIB and receive-queue storage
- active-prefix tracking instead of full rescans
- dirty-prefix export lists for propagation phases
- epoch-based deduplication of queued prefixes
- pre-reserved policy storage after prefix count is known
- dense integer-based fast simulation path
- prefix-level parallelism in the fast simulator
- reusable peer-phase snapshot buffers
- precomputed output text fragments and byte counts
- memory-mapped CSV output
- parallel CSV formatting
- `std::to_chars` for integer formatting

## Repository Map

- [src/main.cpp](/Users/arm44n/Documents/school/3150/BGP%20Simulator/src/main.cpp): CLI entrypoint and timing output
- [src/Simulator.cpp](/Users/arm44n/Documents/school/3150/BGP%20Simulator/src/Simulator.cpp): dense fast simulation and CSV writing
- [src/Graph.cpp](/Users/arm44n/Documents/school/3150/BGP%20Simulator/src/Graph.cpp): graph construction, hierarchy building, classic propagation support
- [src/parser.cpp](/Users/arm44n/Documents/school/3150/BGP%20Simulator/src/parser.cpp): CAIDA graph parsing
- [src/DatasetLoader.cpp](/Users/arm44n/Documents/school/3150/BGP%20Simulator/src/DatasetLoader.cpp): dataset resolution and CSV/text loading
- [src/tests.cpp](/Users/arm44n/Documents/school/3150/BGP%20Simulator/src/tests.cpp): unit and regression tests
- [benchmark.sh](/Users/arm44n/Documents/school/3150/BGP%20Simulator/benchmark.sh): benchmark helper
- [compare_output.sh](/Users/arm44n/Documents/school/3150/BGP%20Simulator/compare_output.sh): output comparison helper
- [instructions.txt](/Users/arm44n/Documents/school/3150/BGP%20Simulator/instructions.txt): assignment specification

## Optimization Backlog

For ideas beyond the optimizations already implemented, see [OPTIMIZATION_IDEAS.md](/Users/arm44n/Documents/school/3150/BGP%20Simulator/OPTIMIZATION_IDEAS.md).

That document lists 200 possible speedup ideas filtered to stay compatible with `instructions.txt`:

- exact output must remain equivalent
- semantics for valley-free routing and ROV must stay intact
- ideas must fit within the 2 CPU and 8 GB RAM grading limits

## Recommended Workflow

For correctness:

```bash
make test
make test_many
```

For performance work:

```bash
make release
SIMULATOR_TIMING=1 ./simulator "bench/many" many_output.csv
bash compare_output.sh "bench/many/ribs.csv" many_output.csv
```

Only keep an optimization if it preserves the same routing decisions and output format.
