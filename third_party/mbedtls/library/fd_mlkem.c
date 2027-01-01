/* FrontDesk: ML-KEM-768 (FIPS 203), what a server needs of it, for the hybrid group
 * X25519MLKEM768. The code is mlkem-native 2.1.0, ../../mlkem, unchanged. */
/* found through the folder library, which every file here is compiled with */
#define MLK_CONFIG_FILE "../../mlkem/mlkem_native_config.h"
#define MLK_CONFIG_PARAMETER_SET 768
#define MLK_CONFIG_EXTERNAL_API_QUALIFIER static
#define MLK_CONFIG_NO_KEYPAIR_API
#define MLK_CONFIG_NO_DECAPS_API
#define MLK_CONFIG_NO_RANDOMIZED_API
#include "../../mlkem/mlkem_native.c"
#include "../../mlkem/mlkem_native.h"

int fd_mlkem768_check(const unsigned char pk[1184])
{
    return PQCP_MLKEM_NATIVE_MLKEM768_check_pk(pk);
}

int fd_mlkem768_enc(unsigned char ct[1088], unsigned char ss[32],
                    const unsigned char pk[1184], const unsigned char coins[32])
{
    return PQCP_MLKEM_NATIVE_MLKEM768_enc_derand(ct, ss, pk, coins);
}
