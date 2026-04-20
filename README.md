# BGP Simulator

This branch is the fast version of the simulator. The normal way to use it is the optimized release build, and the command-line entrypoint already uses the fast execution path.

## 1. How to build so it runs the fast way

Requirements:

- `g++` with C++23 support
- `make`
- `bash`

Build the optimized binary:

```bash
make release
```

That is the build you should use for real runs and benchmarking. It uses the release flags from the `Makefile`, including:

- `-O3`
- `-ffast-math`
- `-march=native`
- `-mtune=native`
- `-flto`
- `-fno-rtti`
- `-DNDEBUG`

Useful build commands:

```bash
make release   # fast build for actual runs
make debug     # slower debug build
make test      # builds and runs the test suite
make test_many # runs the bundled many-dataset regression check
make clean     # removes build artifacts
make rebuild   # clean + release build
```

If the goal is performance, use `make release`.

After building, run the simulator with:

```bash
./simulator ...
```

## 2. Command line format

The simulator supports these two forms:

```bash
./simulator <dataset_dir> [output_csv]
./simulator <graph_file> <anns.csv> <rov_asns.csv> [output_csv]
```

Examples:

```bash
./simulator my_dataset_dir
./simulator my_dataset_dir my_output.csv
./simulator graph.txt anns.csv rov_asns.csv output.csv
```

Notes:

- If you pass a dataset directory, the program automatically finds the newest `CAIDAASGraphCollector_*.txt` file in that directory and uses that together with `anns.csv` and `rov_asns.csv`.
- If you omit `output_csv`, the simulator writes to `ribs.csv`.

## 3. How to run with your own files and verify output

Build the fast binary first:

```bash
make release
```

If you have a dataset directory containing a graph file, `anns.csv`, and `rov_asns.csv`, run:

```bash
./simulator my_dataset_dir my_output.csv
```

If you want to pass the files explicitly, run:

```bash
./simulator graph.txt anns.csv rov_asns.csv my_output.csv
```

To compare your output against an expected CSV file, use:

```bash
bash "bench 2/compare_output.sh" expected_ribs.csv my_output.csv
```

If you want timing output while benchmarking, set `SIMULATOR_TIMING=1`:

```bash
SIMULATOR_TIMING=1 ./simulator my_dataset_dir my_output.csv
```

### Appropriate file formats

The simulator expects three input files.

#### Graph file

The graph file should be a CAIDA-style AS relationship file. The parser accepts either whitespace-separated lines:

```text
1 2 -1
3 4 0
```

or pipe-delimited CAIDA lines:

```text
1|2|-1|bgp
3|4|0|bgp
```

Relationship meanings:

- `-1` means provider-to-customer
- `0` means peer-to-peer

Lines starting with `#` are ignored as comments.

#### `anns.csv`

The announcements file must be CSV with three columns:

```csv
seed_asn,prefix,rov_invalid
```

The loader also accepts:

```csv
asn,prefix,rov_invalid
```

Example:

```csv
seed_asn,prefix,rov_invalid
25,1.2.0.0/16,True
27,1.2.0.0/16,False
```

Accepted boolean values for `rov_invalid` are:

- `True`
- `False`
- `true`
- `false`
- `1`
- `0`

#### `rov_asns.csv`

The ROV file should contain one ASN per line:

```text
174
43
68
27
```

Each listed ASN is treated as ROV-enabled.

#### Output format

The simulator writes a CSV with this format:

```csv
asn,prefix,as_path
```

Example:

```text
1,1.2.0.0/16,"(1, 11537, 10886, 27)"
25,1.2.3.0/24,"(25,)"
```

Single-element paths keep the trailing comma so the output matches the expected benchmark format.

## 4. Speed adaptations

This branch is much faster than the main branch because it avoids a lot of repeated work in the hot path.

### Release build for actual runs

The fast workflow uses `make release`, not a debug build. That gives the compiler much more freedom to inline code, remove overhead, and optimize tight loops.

### Prefixes are turned into small integer IDs

Instead of carrying prefix strings through the hot routing logic, the code interns prefixes once and then uses compact numeric IDs. Integer lookups are much cheaper than repeatedly hashing and comparing strings.

### The BGP route tables use dense vectors

The current branch stores hot routing state in vectors indexed by prefix ID instead of using slower hash-heavy structures in the busiest loops. That cuts down on lookup overhead and improves cache locality.

### The code only exports prefixes that actually changed

The simulator tracks which prefixes became dirty and only re-exports those. It does not keep rescanning every stored route at every propagation step.

### Duplicate export work is filtered out

The branch uses per-prefix epoch marks so the same prefix does not get queued for export over and over within the same phase. That removes a lot of unnecessary repeated propagation work.

### AS-path storage is shared

Announcements do not all own separate copies of the same AS path anymore. Path data is shared across copies, and a new path is only allocated when a node actually installs a winning route and extends it.

### Prefix text is not stored in every announcement

The graph owns the mapping from prefix string to prefix ID. Individual announcements only need the prefix ID, which reduces memory traffic and avoids repeated string handling.

### The graph keeps a direct ASN index

This branch adds a direct table from ASN to `AS*` alongside the normal hash map. For benchmark-shaped inputs, that is much faster than hashing every ASN lookup during graph creation and setup.

### Graph loading is split into parse first, build second

The input parser first reads the graph into compact edge lists, and then the graph is built in a separate pass. That is faster than mutating the full graph object line by line while parsing.

### Adjacency lists reserve their final size up front

Before wiring edges, the code counts how many providers, customers, and peers each AS will have and reserves that capacity. That avoids a lot of vector growth and copying while building the graph.

### Large graph parsing uses memory mapping

The graph parser uses `mmap` and can split large files into chunks. That reduces input overhead and helps large datasets load faster.

### The hierarchy and fast simulation use dense node indices

The fast path converts the graph into dense node arrays and rank arrays. After that, the simulation works mostly with integer node IDs and tight loops instead of pointer-heavy object traversal.

### The fast benchmark path skips the slower object-model execution path

The command-line program uses `Simulator::runDatasetFast`, which builds dense benchmark-ready data directly and computes routes in the optimized path instead of going through the older, more general propagation pipeline.

### Peer processing reuses a snapshot buffer

During the fast simulation, the peer phase needs the pre-peer routing state. This branch reuses one snapshot buffer and refreshes it with a bulk copy instead of rebuilding that state expensively for every prefix.

### CSV writing was heavily optimized

The output path is much faster because it precomputes ASN text metadata, precomputes path text lengths, estimates the exact output size, memory-maps the output file, and writes directly into that mapped memory. That avoids a lot of stream overhead, repeated integer formatting, and temporary string allocation.

### Limited parallelism is used where it helps

The parser, graph preparation, simulation, and CSV writing can use worker threads on large inputs, while still respecting the branch's two-CPU cap.

## Additional notes

### Execution paths

There are two execution paths in the codebase:

- The reference object-model path:
  - `Simulator::buildGraph`
  - `Graph::flattenGraph`
  - `Graph::propagate`
  - `Simulator::dumpCSV`
- The optimized CLI path:
  - `Simulator::runDatasetFast`

The command-line binary uses the optimized fast path.

### Testing

The project includes:

- unit tests for graph creation, cycle detection, parser behavior, peer symmetry, propagation, loop rejection, and ROV
- dataset-loader tests for both supported announcement CSV headers
- regression tests for the provided benchmark datasets on the reference path
- regression tests for the optimized CLI fast path

### Assignment compliance summary

This repository still satisfies the core project requirements:

- builds the AS graph from CAIDA-style relationship files
- tracks each AS's ASN, providers, customers, and peers
- detects provider/customer cycles and exits with a dedicated return code
- applies the required route preference rules
- reads announcements and ROV inputs and writes `ribs.csv`-compatible output
- supports prefixes as opaque strings, so both IPv4 and IPv6-style prefix text work
