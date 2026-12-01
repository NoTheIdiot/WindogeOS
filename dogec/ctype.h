#ifndef DOGEC_CTYPE_H
#define DOGEC_CTYPE_H

static inline int isalnum(int c) {
  return (c >= '0' && c <= '9') ||
         (c >= 'A' && c <= 'Z') ||
         (c >= 'a' && c <= 'z');
}

static inline int isalpha(int c) {
  return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
}

static inline int isdigit(int c) {
  return c >= '0' && c <= '9';
}

static inline int islower(int c) {
  return c >= 'a' && c <= 'z';
}

static inline int isspace(int c) {
  return c == ' ' || (c >= '\t' && c <= '\r');
}

static inline int isupper(int c) {
  return c >= 'A' && c <= 'Z';
}

static inline int tolower(int c) {
  return isupper(c) ? c + ('a' - 'A') : c;
}

static inline int toupper(int c) {
  return islower(c) ? c - ('a' - 'A') : c;
}

#endif
