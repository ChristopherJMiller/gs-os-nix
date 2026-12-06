/* ed25519.h -- whether an Ed25519 signature is valid, as libsodium's
 * crypto_sign_verify_detached says (docs/ED25519.md: the host's Nix checks a
 * narinfo's Sig with it). ed25519.c. */
#ifndef ED25519_H
#define ED25519_H

/* The answer: valid, or the first of libsodium's rules the signature breaks,
 * in its order (ED25519.md "The rules"). ED_CARD_ERROR is the card's fault,
 * never a pass. */
#define ED_OK               0
#define ED_S_NONCANONICAL   1       /* S >= L */
#define ED_R_SMALL          2       /* R on the small-order list */
#define ED_A_NONCANONICAL   3       /* A's y >= p */
#define ED_A_SMALL          4       /* A on the small-order list */
#define ED_A_INVALID        5       /* A's y has no x */
#define ED_MISMATCH         6       /* [S]B - [k]A does not encode to R */
#define ED_CARD_ERROR       7

/* A: the public key, 32 bytes; sig: R then S, 64 bytes; msg: mlen bytes (plan
 * 2's :b, a narinfo's fingerprint). Allocates nothing and runs no bytecode;
 * it needs ED_STACK bytes of C stack, and asks for them (E_NOMEM). */
int ed25519_verify(const uint8_t *A, const uint8_t *sig, const uint8_t *msg, uint32_t mlen);

/* A code's word, as the .exp files have it: "ok", "s-noncanonical", ...,
 * "card-error" */
const char *ed25519_reason(int code);

/* a2min --sig (FRONT_SIG, test only): the vectors on standard input, a line
 * each, their verdicts on standard output (parse.c front_run) */
void sig_front(void);

#endif
