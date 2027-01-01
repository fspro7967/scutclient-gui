// SPDX-License-Identifier: AGPL-3.0-or-later
// 在 Linux 上单独运行轻量版后端，配合 gui/tools/sim-env.sh 测试（见 backend_e2e.py）
#include "../src/backend.h"

int main(void)
{
    return backend_main();
}
