#ifndef BRED4_BRIDGING_CORE_UMBRELLA_H
#define BRED4_BRIDGING_CORE_UMBRELLA_H

#include "core/flo_pool.h"
#include "core/brd_oom.h"
#include "core/brd_file.h"
#include "core/brd_file_error.h"
#include "core/brd_detect.h"
#include "core/brd_file_types.h"
#include "core/brd_doc.h"
#include "core/brd_print.h"
#include "core/brd_print_spans.h"
#include "core/brd_print_row.h"
#include "core/brd_snapshot.h"
#include "core/brd_save.h"
#include "core/brd_width.h"
#include "core/brd_cluster.h"
#include "core/brd_grid.h"
#include "core/brd_view.h"
#include "core/brd_bracket.h"
#include "core/brd_edit_state.h"
#include "core/brd_clip.h"
#include "core/brd_search.h"
#include "core/brd_word.h"
#include "core/brd_mru.h"
#include "core/brd_ini.h"
#include "core/brd_deriv.h"
#include "core/lex/brd_lang.h"
#include "core/lex/brd_lex.h"
#include "core/diag/brd_diag.h"
#include "core/brd_glyphs.h"
#include "platform/mac/mac_vmem.h"

/* tests/posix_vmem.c — test-only VMemOps (mac_vmem_ops is production). */
const VMemOps *posix_vmem_ops(void);

#endif
