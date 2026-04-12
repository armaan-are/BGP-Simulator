# BGP Simulator

This project is a C++ BGP routing simulator for a CAIDA-style AS relationship graph. It builds the AS topology, applies ROV policy to selected ASNs, propagates announcements under valley-free routing, and writes each AS's final local RIB to a CSV file.

## What You Actually Run

The executable is `./simulator`.

It supports exactly two CLI forms:

```bash
./simulator <dataset_dir> [output_csv]
./simulator <graph_file> <anns.csv> <rov_asns.csv> [output_csv]
```

If you omit `output_csv`, the program writes to `ribs.csv`.

## Quick Start

From the project root:

```bash
make all
./simulator "bench 2/prefix" prefix_output.csv
```

That is the simplest verified way to run the simulator in this repo.

To check the output against the provided expected file:

```bash
bash "bench 2/compare_output.sh" "bench 2/prefix/ribs.csv" prefix_output.csv
```

## Build

Requirements:

- `g++` with C++23 support
- `make`
- `bash` if you want to use the comparison script

Build the simulator:

```bash
make all
```

Clean build artifacts:

```bash
make clean
```

Rebuild from scratch:

```bash
make rebuild
```

## Run Modes

### 1. Run Using a Dataset Directory

Use this when you have a folder containing:

- `anns.csv`
- `rov_asns.csv`
- one or more files named `CAIDAASGraphCollector_*.txt`

Example:

```bash
./simulator "bench 2/prefix" prefix_output.csv
./simulator "bench 2/subprefix" subprefix_output.csv
./simulator "bench 2/many" many_output.csv
```

Behavior:

- the simulator looks inside the directory for `anns.csv`
- it looks inside the directory for `rov_asns.csv`
- it picks the lexicographically latest `CAIDAASGraphCollector_*.txt`
- it writes results to the output file you pass, or `ribs.csv` if omitted

So this command:

```bash
./simulator "bench 2/prefix"
```

will create:

```text
ribs.csv
```

in the project root.

### 2. Run Using Explicit Files

Use this when you want to point at each input file directly:

```bash
./simulator graph.txt anns.csv rov_asns.csv output.csv
```

Example shape:

```bash
./simulator data/as_graph.txt path/to/anns.csv path/to/rov_asns.csv output.csv
```

## Input File Formats

### Graph File

The graph parser accepts either whitespace-delimited lines like:

```text
1 2 -1
3 4 0
```

or CAIDA pipe-delimited lines like:

```text
1|2|-1|bgp
3|4|0|bgp
```

Supported relationship values:

- `-1`: provider to customer
- `0`: peer to peer

Comment lines starting with `#` are ignored.

### Announcements CSV

The announcements file should have three columns:

```csv
seed_asn,prefix,rov_invalid
```

Example:

```csv
seed_asn,prefix,rov_invalid
25,1.2.0.0/16,True
27,1.2.0.0/16,False
```

Accepted boolean values for `rov_invalid`:

- `True`
- `False`
- `true`
- `false`
- `1`
- `0`

The loader accepts either `seed_asn,prefix,rov_invalid` or `asn,prefix,rov_invalid`.

### ROV ASN File

This file contains one ASN per line:

```text
174
43
68
27
```

Each listed ASN gets ROV enabled and drops invalid announcements.

## Output

The simulator writes a CSV with:

- `asn`
- `prefix`
- `as_path`

Example:

```text
1,1.2.0.0/16,"(1, 11537, 10886, 27)"
25,1.2.3.0/24,"(25,)"
```

Single-element paths intentionally include the trailing comma to match the benchmark format.

## Tests

Run the full regression suite with:

```bash
make test
```

That suite includes:

- focused unit/system tests for parsing, graph ranking, propagation rules, loop rejection, and ROV behavior
- end-to-end regressions against the professor-provided `bench 2/prefix`, `bench 2/many`, and `bench 2/subprefix` datasets

If you only want to rebuild the test binary without running it:

```bash
make test_runner
```

## Verified Commands In This Repo

These commands were verified against the current checkout:

```bash
make all
make test
./simulator "bench 2/prefix" prefix_output.csv
bash "bench 2/compare_output.sh" "bench 2/prefix/ribs.csv" prefix_output.csv
```

## Notes

- `make run` is not very useful here because `./simulator` requires command-line arguments.
- The benchmark datasets live under `bench 2/`.
- The program exits with an error if it detects a provider/customer cycle in the graph.
