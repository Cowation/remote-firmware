/*
 * User-owned linker augmentation for persistent IR records.
 *
 * The final 16 KiB (16 aligned 1 KiB pages) is outside the firmware image and
 * belongs exclusively to storage_profiles.c. The assertion turns a growing
 * firmware image into a link error before it can overlap saved records.
 */
__storage_start__ = ORIGIN(FLASH) + LENGTH(FLASH) - 16K;
__storage_end__ = ORIGIN(FLASH) + LENGTH(FLASH);

ASSERT(LOADADDR(.data) + SIZEOF(.data) <= __storage_start__,
       "firmware image overlaps persistent IR storage")
