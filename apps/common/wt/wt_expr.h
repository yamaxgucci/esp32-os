/*
 * wt - formulas.  What a person types is read once into a tree and the tree is
 * walked for every point of a table; no sound is ever made by it directly.
 *
 *   variables   x   place in the cycle, 0..1        t   the same as an angle, 0..2 pi
 *               w   place in the table, 0..1        n   number of a harmonic, from 1
 *               pi e
 *   operators   + - * / ^ %   < > <= >= == !=   ? :   ( )
 *   functions   sin cos tan asin... see k_fn in wt_expr.c
 *   sums        sum(k, 1, 8, sin(k*t)/k)  - k is any free letter
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
 */
#ifndef WT_EXPR_H
#define WT_EXPR_H

#include <stdint.h>

#define WT_EXPR_NODES 160
#define WT_EXPR_DEPTH 28   /* how deep brackets may go: the walk is recursive */
#define WT_EXPR_VARS 8

typedef struct { uint8_t op, n; int16_t a, b, c, d; float v; } wt_node;
typedef struct {
    wt_node  node[WT_EXPR_NODES];
    int      n, root;
    uint8_t  uses_w;                /* the shape changes along the table */
    float    var[WT_EXPR_VARS];     /* x t w n, then those of the sums */
    uint32_t rnd;
    const char *error;              /* why it could not be read, 0 if it could */
    int      at;                    /* and where in the text */
    /* used while reading only */
    const char *s, *s0;
    char     name[WT_EXPR_VARS];
    int      nvar, depth;
} wt_expr;

enum { WT_VX, WT_VT, WT_VW, WT_VN };

int   wt_expr_parse(wt_expr *e, const char *text);   /* 1: understood */
float wt_expr_eval(wt_expr *e);                      /* with var[] as set; never NaN or infinite */
/* how many steps one evaluation takes, sums counted out: what a table will cost */
uint32_t wt_expr_cost(const wt_expr *e);

#endif /* WT_EXPR_H */
