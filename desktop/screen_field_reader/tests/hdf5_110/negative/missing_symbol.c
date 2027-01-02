/* Negative fixture: a shared library whose unused function needs a symbol that no
 * library defines. Lazy binding would hide it until that function is called. */
extern int h110_symbol_defined_nowhere(void);
int h110_negative_unused(void) {
    return h110_symbol_defined_nowhere();
}
int h110_negative_used(void) {
    return 7;
}
