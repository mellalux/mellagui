/* nn.h - runs a small neural network from an ONNX file (the two face models of faceid.c; no library). float32 only, a batch of one, tensors of up to
 * four dimensions (N C H W). Only the operations those models use: Conv, BatchNormalization, PRelu, Relu, Sigmoid, MaxPool, Resize (nearest), Add, Sub,
 * Mul, Gemm, Flatten, Reshape, Transpose, Dropout (passes through). A file with anything else is refused when it is loaded. One thread. */
#ifndef MELLAGUI_NN_H
#define MELLAGUI_NN_H

#include <stdbool.h>
#include <stddef.h>

struct nn;

struct nn *nn_load(const char *path, char *err, size_t cap);        /* NULL: err says why */
void nn_free(struct nn *net);

/* Runs the network on one picture of c planes of h * w (the file's own idea of the input's size is not looked at). */
bool nn_run(struct nn *net, const float *input, int c, int h, int w, char *err, size_t cap);

/* An output of the last run by its name: its values and, when asked, how many; NULL when there is none. Good until the next run. */
const float *nn_output(const struct nn *net, const char *name, size_t *n);

/* The convolution checked against a plain one; true when they agree. */
bool nn_selftest(void);

#endif
