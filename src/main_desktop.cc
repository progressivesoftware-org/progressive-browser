// SPDX-License-Identifier: AGPL-3.0-only
// Desktop entrypoint forwarding CLI arguments to pb_main.
int pb_main(int argc, char **argv);
int main(int argc, char **argv) { return pb_main(argc, argv); }
