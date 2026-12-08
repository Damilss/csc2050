/**
 * author: Emilio Scott <escott15@calpoly.edu>
 * date: 2026-12-02
 * file: ints.h
 *
 * aliasing stdint to make it faster to typing
 */
#ifndef INTS_H
#define INTS_H

#include <stdint.h>

typedef int8_t i8;
typedef int16_t i16;
typedef int32_t i32;
typedef int64_t i64;
typedef uint8_t u8;

typedef uint16_t u16;
typedef uint32_t u32;
typedef uint64_t u64;

#define MIN(a, b) ((u64)(a) < (u64)(b) ? (a) : (b))
#define MAX(a, b) ((u64)(a) > (u64)(b) ? (a) : (b))

#endif /* INTS_H */
