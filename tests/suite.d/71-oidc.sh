# OpenID Connect login: ID token checks and claims (C), and the login flow against a small provider
build_test -Wall -Wextra -O2 -fsanitize=undefined -fno-sanitize-recover=all -I"$REPO_ROOT/payload/source" \
    -o "$BUILD_DIR/test_oidc_claims" "$SCRIPT_DIR/test_oidc_claims.c" \
    "$REPO_ROOT"/payload/source/{oidc_claims,sha256,cJSON}.c -lm
"$BUILD_DIR/test_oidc_claims"
python3 "$SCRIPT_DIR/test_oidc_login.py"
