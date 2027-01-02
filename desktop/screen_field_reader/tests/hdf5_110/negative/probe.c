/* Calls only the defined function of the negative library. */
int h110_negative_used(void);
int main(void) {
    return h110_negative_used() == 7 ? 0 : 1;
}
