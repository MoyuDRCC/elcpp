// 组件统一入口（08 §1.1）。
#pragma once

#include "el/config.h"
#include "el/widgets/primitives.h"
#include "el/widgets/rich_text.h"
#include "el/widgets/virtual_list.h"
#include "el/widgets/button.h"
#include "el/widgets/input.h"
#include "el/widgets/input_number.h"
#include "el/widgets/toggle.h"
#include "el/widgets/slider.h"
#include "el/widgets/rate.h"
#include "el/widgets/display.h"
#include "el/widgets/steps.h"
#include "el/widgets/collapse.h"
#include "el/widgets/descriptions.h"
#include "el/widgets/statistic.h"
#include "el/widgets/timeline.h"
#include "el/widgets/skeleton.h"
#include "el/widgets/avatar.h"
#include "el/widgets/image.h"
#include "el/widgets/tree.h"
#include "el/widgets/form.h"
#include "el/widgets/table.h"
#include "el/widgets/select.h"
#include "el/widgets/tree_select.h"
#include "el/widgets/autocomplete.h"
#include "el/widgets/input_tag.h"
#include "el/widgets/cascader.h"
#include "el/widgets/date_picker.h"
#include "el/widgets/time_picker.h"
#include "el/widgets/calendar.h"
#include "el/widgets/transfer.h"
#include "el/widgets/upload.h"
#include "el/widgets/carousel.h"
#include "el/widgets/color_picker.h"
#include "el/widgets/tour.h"
#include "el/widgets/watermark.h"
#include "el/widgets/input_otp.h"
#include "el/widgets/mention.h"
#include "el/widgets/anchor.h"
#include "el/widgets/code.h"
#include "el/widgets/pagination.h"
#include "el/widgets/overlay.h"
#include "el/widgets/notification.h"
#include "el/widgets/popconfirm.h"
#include "el/widgets/tabs.h"
#include "el/widgets/menu.h"
#include "el/widgets/menu_bar.h"
#include "el/widgets/toolbar.h"
#include "el/widgets/command_palette.h"
#include "el/widgets/status_bar.h"
#include "el/widgets/splitter.h"
#include "el/widgets/dropdown.h"
#include "el/widgets/contextmenu.h"
#include "el/widgets/feedback.h"
#include "el/widgets/feedback_service.h"
#include "el/widgets/chart.h"
#include "el/widgets/viewport_canvas.h"
#include "el/widgets/canvas_tools.h"
#if !defined(EL_NO_GRAPH)
#include "el/widgets/node_graph.h"
#endif
#if !defined(EL_NO_MATH)
#include "el/widgets/formula.h"
#endif
#if !defined(EL_NO_MERMAID)
#include "el/widgets/mermaid.h"
#endif
#if !defined(EL_NO_MARKDOWN)
#include "el/widgets/markdown.h"
#endif
#if !defined(EL_NO_TERMINAL)
#include "el/widgets/terminal.h"
#endif
#if !defined(EL_NO_EDITOR)
#include "el/widgets/code_editor.h"
#endif
#include "el/widgets/shortcut_recorder.h"
#include "el/widgets/rich_composer.h"
#if !defined(EL_NO_DOCK)
#include "el/widgets/dock_space.h"
#include "el/widgets/workspace_dock.h"
#endif
#if !defined(EL_NO_SPREADSHEET)
#include "el/widgets/spreadsheet.h"
#endif
#if !defined(EL_NO_DOCX)
#include "el/widgets/docx_viewer.h"
#endif
#if !defined(EL_NO_PPTX)
#include "el/widgets/pptx_viewer.h"
#endif
#if !defined(EL_NO_PDF)
#include "el/widgets/pdf_viewer.h"
#endif
#if !defined(EL_NO_WEBVIEW)
#include "el/widgets/webview.h"
#endif
