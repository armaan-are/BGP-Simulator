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
- `-ffast-math` for additional math simplification in the optimized release path
- `-march=native -mtune=native` to tune the release binary for the current machine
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

### 7. Cold-start graph loading optimized around parsed edge batches

The graph file is no longer parsed by mutating the graph one line at a time.

What it does:

- parses the CAIDA file into compact edge vectors first
- tracks the maximum ASN during parsing
- creates each AS object once
- wires provider/customer and peer adjacency lists in a second pass
