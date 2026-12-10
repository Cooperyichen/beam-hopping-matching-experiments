# Satellite module source overlay

These eleven C++ files include all changes between [the collaborator base](https://github.com/YektaDemirci/sns3_dynamic_bh/tree/34c9c50fe0fe186b60cca82bdeba085273ddfe79) and research snapshot `871e7cbfe4cfac68c6530d284a888b991b9bd2f3`. Paths mirror the satellite module in ns-3. The [installer](../../examples/sns3/bootstrap.sh) fetches the pinned base and applies these files in a new directory.

The original authors retain their copyright. The satellite module ships under the [GNU General Public License](LICENSE). Research changes through 2026-12-08 cover trace flushing, the reservation clock, per-cell deficit feedback, fixed and flexible matching, transmitter channel selection and the packet experiment. See the [experiment guide](../../docs/sns3.md).
