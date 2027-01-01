# Sourced, after MODEL is set: MODEL_DEFS, the preprocessor flags that tell
# our headers about the memory model.  Every script that preprocesses C for
# minic passes them, so that a type means the same in every object of a link.
#
# FAR_DATA: data pointers are 4 bytes, so stdint.h makes uintptr_t 4 bytes.
case "$MODEL" in
compact|large|huge) MODEL_DEFS="-DFAR_DATA=1" ;;
*)                  MODEL_DEFS="" ;;
esac
