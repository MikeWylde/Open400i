# Portable RPG and COBOL profile (pilot)

**Status:** host-side examples and a runner are present. They are separate
development tools and are not integrated into the PPC64 guest or job system.
IBM i source portability remains unverified until the fixtures are compiled
and run on a licensed IBM i system.

The portability promise is source-level: a learner keeps one source file and
builds it separately with Open400i's selected open-source implementation and
with the IBM i compiler. Open400i will not read IBM i program objects or use
IBM compiler binaries. A feature enters the portable profile only after the
same example has been compiled and run on both paths with matching results.

## Proposed first targets

| Track | IBM i reference | Open-source candidate | Current decision |
| --- | --- | --- | --- |
| COBOL | ILE COBOL on IBM i 7.5 | GnuCOBOL 3.2.0 host compiler/runtime | Pilot a conservative COBOL-85 subset; its IBM dialect mode is only a diagnostic aid. |
| RPG | ILE RPG IV, IBM i 7.5 | JaRIKo 2.2.0 interpreter on the JVM | Pilot classic fixed-format RPG IV; the documented features do not establish full ILE RPG compatibility. |

These are pinned evaluation baselines, not a claim that either project is a
drop-in IBM i compiler. Keep them as external tools and check their current
licenses and dependencies before redistributing binaries. GnuCOBOL's compiler
is GPL-3.0-or-later and its runtime libraries are LGPL; JaRIKo is Apache-2.0.
The JaRIKo project documents JDK 21 or later and provides its own Gradle
wrapper. A fat JAR can be built from its v2.2.0 source with `./gradlew fatJar`.
GnuCOBOL 3.2.0 is the stable source release selected for the pilot.

The examples live in `examples/languages/`. Run `make check-languages` to
execute whichever local toolchains are configured. The RPG check uses
`JARIKO_JAR=/path/to/rpgJavaInterpreter-core-all.jar make check-languages`.
The runner does not download tools: it prints `SKIP` for missing prerequisites
and exits with status 2 if neither example can run. COBOL output is compared to
`examples/languages/expected/total.txt`; JaRIKo's `DSPLY` output is displayed
for review because its formatting is interpreter-specific.

To prepare the pinned candidates from their upstream sources:

```bash
# GnuCOBOL 3.2.0: install/build the upstream release, then verify `cobc --version`.
# JaRIKo 2.2.0 (requires JDK 21+):
git clone --branch v2.2.0 --depth 1 https://github.com/smeup/jariko.git /tmp/jariko
cd /tmp/jariko
./gradlew fatJar
cd -
JARIKO_JAR=/tmp/jariko/rpgJavaInterpreter-core/build/libs/rpgJavaInterpreter-core-all.jar \
  make check-languages
```

The JaRIKo Gradle wrapper downloads Gradle and build dependencies. The check
script itself performs no downloads. Do not copy JaRIKo or GnuCOBOL binaries
into this repository; keep them as separately installed tools for this pilot.

IBM i 7.5 is the first proposed comparison target because the IBM references
describe the current ILE RPG and ILE COBOL language surfaces. IBM i 7.6 can be
added as a second target after the initial examples pass. The exact compiler
options and PTF levels must be recorded with each conformance run.

### COBOL pilot

- Start with standard COBOL-85 statements accepted by both compilers.
- Keep source fixed-format for the first examples; introduce free-format as a
  separate profile after both compilers pass the same fixtures.
- Pinned host baseline: GnuCOBOL 3.2.0; command `cobc -std=cobol85 -x` with an
  explicit output path. `examples/languages/cobol/total.cob` exercises decimal
  addition and display formatting.
- Reserve `-std=ibm-strict` for experiments and porting diagnostics. GnuCOBOL
  documents IBM dialect configuration, but explicitly describes the option as
  compatibility behavior; it does not claim ILE COBOL conformance.
- Exclude IBM i file assignment, display files, ICF, ILE binding, IBM APIs,
  embedded SQL, and CCSID-dependent behavior from the first portable subset.

### RPG pilot

- Pinned host baseline: JaRIKo 2.2.0, using its standalone fat JAR. Start with
  fixed-format RPG IV because the interpreter documents operation-code
  support; `examples/languages/rpg/total.rpgle` exercises a declaration,
  arithmetic, and `DSPLY`. Expand to free-form procedures only after separate
  tests establish host and IBM i behavior.
- Use `DSPLY` only as a temporary teaching output operation. A later Open400i
  adapter can map a documented portable output API without changing business
  calculations.
- Exclude DDS, display files, subfiles, CL, data queues, data areas, native
  record-level database I/O, embedded SQL, and undocumented system interfaces
  until each has a defined cross-platform mapping.
- JaRIKo is an interpreter, not an ILE compiler/runtime. Test the exact syntax
  and semantics on JaRIKo and IBM i before calling any example portable.

## Shared conformance suite

Keep one source copy per case and a text file with its expected output. Run it
through the host compiler/interpreter and through IBM i when a licensed system
is available. The first cases should cover:

1. decimal arithmetic, rounding, overflow, and signed values;
2. strings, comparisons, conditions, and loops;
3. records and arrays in memory;
4. a subprogram/procedure call with parameters and a returned result;
5. file I/O only after its portable record format and EOF/error behavior are
   specified.

Record compiler name/version, command options, IBM i release and PTF level,
source format/CCSID, return code, and output. A passing host-only run is useful
for learning, but it does not prove source portability to IBM i.

## Build and licensing boundary

Both candidates initially run on the host. GnuCOBOL translates COBOL through C
and uses a native C compiler; its compiler is GPL-licensed and its runtime
libraries are LGPL-licensed. JaRIKo is a Kotlin/JVM RPG interpreter published
under Apache-2.0. Keep them as external development dependencies until the
versions, transitive dependencies, packaging terms, and runtime requirements
have been reviewed. Do not copy their code into the kernel or promise that their
programs run as PPC64 MI ELFs. A later Open400i job adapter can connect the
language runtimes to the guest's own job and output services.

## References

- [IBM i 7.5 ILE RPG reference: fully free-form statements](https://www.ibm.com/docs/en/i/7.5.0?topic=statements-fully-free-form)
- [IBM i 7.5 ILE COBOL language reference](https://www.ibm.com/docs/en/i/7.5.0?topic=cobol-ile-language-reference)
- [GnuCOBOL manual: dialect configuration](https://gnucobol.sourceforge.io/doc/gnucobol.html)
- [GnuCOBOL FAQ: dependencies, compiler pipeline, dialects, and licenses](https://gnucobol.sourceforge.io/faq/)
- [GnuCOBOL 3.2.0 release files](https://sourceforge.net/projects/gnucobol/files/gnucobol/)
- [JaRIKo v2.2.0 source and Apache-2.0 license](https://github.com/smeup/jariko/tree/v2.2.0)
- [JaRIKo development guide: JDK requirement and building/running the fat JAR](https://github.com/smeup/jariko/blob/v2.2.0/docs/development.md)
