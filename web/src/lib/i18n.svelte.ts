// Bilingual UI translations (Tiếng Việt đầy đủ dấu + English) with Svelte 5 reactivity.

export type Lang = 'vi' | 'en';

function loadLang(): Lang {
  try {
    const saved = localStorage.getItem('ui.lang');
    if (saved === 'vi' || saved === 'en') return saved;
  } catch {
    /* private mode */
  }
  return typeof navigator !== 'undefined' && navigator.language?.toLowerCase().startsWith('vi') ? 'vi' : 'en';
}

export const i18n = $state<{ lang: Lang }>({
  lang: loadLang(),
});

export function setLang(lang: Lang) {
  i18n.lang = lang;
  try {
    localStorage.setItem('ui.lang', lang);
  } catch {
    /* private mode */
  }
  if (typeof document !== 'undefined') {
    document.documentElement.lang = lang;
  }
}

const DICT = {
  // Navigation & App
  nav_printer: { vi: 'Máy in', en: 'Printer' },
  nav_files: { vi: 'Tệp tin', en: 'Files' },
  nav_process: { vi: 'Xử lý ảnh / CCCD', en: 'Process' },
  nav_settings: { vi: 'Cài đặt', en: 'Settings' },
  nav_back: { vi: 'Quay lại menu', en: 'Back to the menu' },
  nav_hello: { vi: 'Bạn muốn làm gì hôm nay?', en: 'What would you like to do?' },
  nav_desc_printer: { vi: 'Trạng thái, in thử và lịch sử lệnh in', en: 'Status, test page and print jobs' },
  nav_desc_files: { vi: 'Lưu trữ PDF và ảnh để in hoặc tải về', en: 'PDFs and pictures: print or download' },
  nav_desc_process: { vi: 'Xoay, cắt viền, ghép 2 mặt CCCD, xuất PDF', en: 'Rotate, crop, ID card copies, PDF' },
  nav_desc_settings: { vi: 'Wi-Fi, AirPrint, đèn RGB, cập nhật OTA & nhật ký', en: 'Wi-Fi, AirPrint, RGB LED, OTA update & logs' },

  // Status badges
  st_connecting: { vi: 'Đang kết nối…', en: 'Connecting…' },
  st_reconnecting: { vi: 'Đang kết nối lại…', en: 'Reconnecting…' },
  st_unavailable: { vi: 'Không khả dụng', en: 'Unavailable' },
  st_not_connected: { vi: 'Chưa cắm máy in', en: 'Not connected' },
  st_no_printer: { vi: 'Chưa có máy in', en: 'No printer' },
  st_printing: { vi: 'Đang in', en: 'Printing' },
  st_ready: { vi: 'Sẵn sàng', en: 'Ready' },
  st_online: { vi: 'Trực tuyến', en: 'Online' },
  st_out_of_paper: { vi: 'Hết giấy', en: 'Out of paper' },
  st_printer_error: { vi: 'Lỗi máy in', en: 'Printer error' },
  st_stopped: { vi: 'Đã dừng', en: 'Stopped' },
  st_empty: { vi: 'Trống', en: 'Empty' },
  st_ap_setup: { vi: 'Chế độ cài đặt · 192.168.4.1', en: 'Setup AP · 192.168.4.1' },
  st_wifi_diag: { vi: 'Wi-Fi & chẩn đoán', en: 'Wi-Fi & diagnostics' },
  st_low_toner: { vi: 'Sắp hết mực', en: 'low' },

  // PrinterView
  pr_upload_print: { vi: 'Tải lên & in', en: 'Upload & print' },
  pr_from_files: { vi: 'In từ Tệp tin', en: 'Print from Files' },
  pr_test_page: { vi: 'In trang thử', en: 'Test page' },
  pr_sending: { vi: 'Đang gửi…', en: 'Sending…' },
  pr_test_sent: { vi: 'Đã gửi trang in thử A4 (600 dpi) sang máy in!', en: 'Test page (A4 600 dpi) sent to printer!' },
  pr_test_failed: { vi: 'Gửi trang in thử thất bại', en: 'Test page failed' },
  pr_choose_file: { vi: 'Chọn tệp để in', en: 'Choose a file to print' },
  pr_only_pdf_img: { vi: 'Vui lòng chọn tệp PDF hoặc hình ảnh', en: 'Choose a PDF or an image' },
  pr_cannot_open: { vi: 'Không thể mở', en: 'Cannot open' },
  pr_canceling: { vi: 'Đang hủy: máy sẽ hoàn tất trang hiện tại và đẩy giấy ra', en: 'Canceling: the sheet is finished and ejected' },
  pr_cannot_cancel: { vi: 'Không thể hủy lệnh', en: 'Cannot cancel' },
  pr_waiting_doc: { vi: 'Đang chờ nhận tài liệu', en: 'Waiting for the document' },
  pr_received: { vi: 'đã nhận', en: 'received' },
  pr_from: { vi: 'từ', en: 'from' },
  pr_cancel: { vi: 'Hủy', en: 'Cancel' },
  pr_toner: { vi: 'Mực in & Bộ đếm trang', en: 'Toner & Page Counter' },
  pr_toner_unknown: { vi: 'không rõ', en: 'unknown' },
  pr_toner_refill_note: { vi: 'Tự động trừ theo bộ đếm trang phần cứng (@PJL INFO PAGECOUNT) đọc trực tiếp từ máy in HP.', en: 'Auto-tracked via real hardware page counter (@PJL INFO PAGECOUNT) read directly from the HP printer.' },
  pr_toner_not_reported: { vi: 'Chưa thiết lập mốc mực — bấm "Thiết lập / Nạp mực" để bắt đầu theo dõi % mực tự động theo bộ đếm trang phần cứng.', en: 'Not calibrated yet — click "Calibrate / Refill" to track toner % automatically from the hardware page counter.' },
  pr_toner_lifetime: { vi: 'Tổng số trang máy đã in', en: 'Lifetime pages printed' },
  pr_toner_remaining: { vi: 'Còn lại ước tính: ~{rem} / {yield} trang', en: 'Estimated remaining: ~{rem} / {yield} pages' },
  pr_toner_calibrate: { vi: 'Thiết lập / Nạp mực', en: 'Calibrate / Refill' },
  pr_toner_refill_btn: { vi: 'Mới nạp / thay hộp mực (100%)', en: 'Just refilled / new cartridge (100%)' },
  pr_toner_cur_pct: { vi: 'Mức mực hiện tại', en: 'Current toner level' },
  pr_toner_yield: { vi: 'Định mức hộp mực (số trang)', en: 'Cartridge yield (pages)' },
  pr_toner_save: { vi: 'Lưu mốc mực', en: 'Save calibration' },
  pr_toner_saved: { vi: 'Đã cập nhật mốc theo dõi mực in!', en: 'Toner tracking updated!' },
  pr_toner_refreshed: { vi: 'Đã đọc lại bộ đếm trang từ máy in', en: 'Refreshed hardware page counter' },
  pr_toner_err: { vi: 'Lỗi cập nhật mực', en: 'Toner update error' },
  pr_toner_black_name: { vi: 'Mực đen (CF248A)', en: 'Black Toner (CF248A)' },
  pr_no_printer_connected: { vi: 'Chưa kết nối máy in vào cổng USB OTG.', en: 'No printer connected.' },
  pr_recent_jobs: { vi: 'Lịch sử lệnh in', en: 'Recent jobs' },
  pr_no_jobs: { vi: 'Chưa có lệnh in nào từ lúc khởi động.', en: 'No jobs since the printer box started.' },
  pr_other_ways: { vi: 'Các cách in khác', en: 'Other ways to print' },
  pr_other_ways_desc: {
    vi: 'iPhone, iPad & Mac: AirPrint (Chia sẻ → In). Android: Dịch vụ in mặc định / Mopria. Windows: Thêm máy in IPP ({uri}). Nhấn đúp nút BOOT trên ESP32-S3 để in trang thử; nhấn giữ 5 giây để đặt lại Wi-Fi.',
    en: 'iPhone, iPad & Mac: AirPrint (Share → Print). Android: Default Print Service / Mopria. Windows: Add IPP printer ({uri}). Double-press BOOT on the ESP32-S3 for a test page; hold 5 s to reset Wi-Fi.',
  },
  job_pending: { vi: 'Đang chờ', en: 'Waiting' },
  job_held: { vi: 'Tạm giữ', en: 'Held' },
  job_processing: { vi: 'Đang in', en: 'Printing' },
  job_completed: { vi: 'Hoàn tất', en: 'Done' },
  job_canceled: { vi: 'Đã hủy', en: 'Canceled' },
  job_aborted: { vi: 'Thất bại', en: 'Failed' },
  reason_toner_low: { vi: 'Mực in sắp hết', en: 'Toner is running low' },
  reason_toner_empty: { vi: 'Hộp mực đã hết hoặc chưa lắp', en: 'Toner cartridge is empty or missing' },
  reason_media_empty: { vi: 'Hết giấy: vui lòng nạp thêm giấy vào khay', en: 'Out of paper: load paper in the tray' },
  reason_media_jam: { vi: 'Kẹt giấy', en: 'Paper jam' },
  reason_cover_open: { vi: 'Nắp máy in đang mở', en: 'The cover is open' },
  reason_offline: { vi: 'Máy in chưa được kết nối', en: 'The printer is not connected' },
  reason_other_error: { vi: 'Máy in báo lỗi (kiểm tra nắp máy / kẹt giấy)', en: 'Printer reported an error (check cover / paper)' },
  time_just_now: { vi: 'vừa xong', en: 'just now' },
  time_min_ago: { vi: 'phút trước', en: 'min ago' },
  time_h_ago: { vi: 'giờ trước', en: 'h ago' },
  time_d_ago: { vi: 'ngày trước', en: 'd ago' },

  // FilesView
  fl_title: { vi: 'Tệp tin', en: 'Files' },
  fl_sub: { vi: 'Chỉ lưu cục bộ trên trình duyệt này', en: 'Kept in this browser only' },
  fl_select: { vi: 'Chọn', en: 'Select' },
  fl_done: { vi: 'Xong', en: 'Done' },
  fl_upload: { vi: 'Tải lên', en: 'Upload' },
  fl_all: { vi: 'Tất cả', en: 'All' },
  fl_uploads: { vi: 'Đã tải lên', en: 'Uploads' },
  fl_made_here: { vi: 'Tạo tại đây', en: 'Made here' },
  fl_empty_title: { vi: 'Chưa có tệp nào', en: 'No files yet' },
  fl_empty_desc: { vi: 'Tải lên tệp PDF hoặc hình ảnh (hoặc kéo thả vào đây): tệp được lưu sẵn trên trình duyệt để in hoặc ghép trang.', en: 'Upload PDFs or pictures (or drop them here): they stay in this browser ready to print or process.' },
  fl_today: { vi: 'Hôm nay', en: 'Today' },
  fl_yesterday: { vi: 'Hôm qua', en: 'Yesterday' },
  fl_select_day: { vi: 'Chọn cả ngày này', en: 'Select the whole day' },
  fl_add_process: { vi: 'Đưa sang Xử lý', en: 'Add to Process' },
  fl_rename: { vi: 'Đổi tên', en: 'Rename' },
  fl_delete: { vi: 'Xóa', en: 'Delete' },
  fl_print: { vi: 'In', en: 'Print' },
  fl_download: { vi: 'Tải xuống', en: 'Download' },
  fl_open: { vi: 'Mở', en: 'Open' },
  fl_drop: { vi: 'Thả tệp vào để thêm', en: 'Drop to add' },
  fl_selected: { vi: 'đã chọn', en: 'selected' },
  fl_bulk_hint_picked: { vi: 'Tệp PDF sẽ giữ đúng thứ tự bạn đã chọn.', en: 'The PDF keeps the order you picked them in.' },
  fl_bulk_hint_empty: { vi: 'Chạm vào các tệp để chọn.', en: 'Tap files to pick them.' },
  fl_none: { vi: 'Bỏ chọn', en: 'None' },
  fl_save_pdf: { vi: 'Lưu thành PDF', en: 'Save as PDF' },
  fl_confirm_del_one: { vi: 'Xóa "{name}" khỏi trình duyệt này?', en: 'Delete "{name}" from this browser?' },
  fl_confirm_del_many: { vi: 'Xóa {n} tệp khỏi trình duyệt này?', en: 'Delete {n} files from this browser?' },
  fl_deleted_many: { vi: 'Đã xóa {n} tệp', en: 'Deleted {n} files' },
  fl_new_name: { vi: 'Tên mới', en: 'New name' },
  fl_saved_pdf: { vi: 'Đã lưu {name} vào Tệp tin', en: 'Saved {name} to Files' },
  fl_pdf_err: { vi: 'Không thể tạo tệp PDF', en: 'Could not make the PDF' },
  fl_added_process: { vi: 'Đã thêm {n} trang vào Xử lý', en: 'Added {n} page(s) to Process' },
  fl_only_pdf_img_item: { vi: 'chỉ hỗ trợ PDF và hình ảnh', en: 'only PDFs and images' },
  fl_image: { vi: 'Hình ảnh', en: 'Image' },
  fl_more_actions: { vi: 'Thêm thao tác', en: 'More actions' },

  // ProcessView
  pc_title: { vi: 'Xử lý ảnh & CCCD', en: 'Process' },
  pc_desc: { vi: 'Ghép nhiều trang, xoay, cắt viền, ghép 2 mặt thẻ CCCD/GPLX và xuất thành tệp PDF.', en: 'Put pages together, turn and crop them, make ID card copies, and save the result as a PDF.' },
  pc_add_files: { vi: 'Thêm từ Tệp tin', en: 'Add from Files' },
  pc_id_card: { vi: 'Ghép 2 mặt CCCD', en: 'ID card copy' },
  pc_clear: { vi: 'Xóa hết', en: 'Clear' },
  pc_empty_title: { vi: 'Chưa có trang nào', en: 'Nothing here yet' },
  pc_empty_desc: { vi: 'Thêm ảnh hoặc trang PDF từ Tệp tin, hoặc bấm Ghép 2 mặt CCCD để đặt cả 2 mặt thẻ trên 1 tờ A4.', en: 'Add pictures or PDF pages from Files, or start an ID card copy: both sides of a card on one sheet.' },
  pc_tag_card: { vi: 'Thẻ CCCD', en: 'ID card' },
  pc_rot_left: { vi: 'Xoay trái', en: 'Rotate left' },
  pc_rot_right: { vi: 'Xoay phải', en: 'Rotate right' },
  pc_crop: { vi: 'Cắt viền', en: 'Crop' },
  pc_edit: { vi: 'Chỉnh sửa', en: 'Edit' },
  pc_move_prev: { vi: 'Chuyển lên trước', en: 'Move earlier' },
  pc_move_next: { vi: 'Chuyển ra sau', en: 'Move later' },
  pc_remove: { vi: 'Gỡ bỏ', en: 'Remove' },
  pc_page_size: { vi: 'Khổ giấy', en: 'Page size' },
  pc_as_cropped: { vi: 'Theo khung cắt', en: 'As cropped' },
  pc_quality: { vi: 'Chất lượng', en: 'Quality' },
  pc_small: { vi: 'Nhẹ', en: 'Small' },
  pc_standard: { vi: 'Tiêu chuẩn', en: 'Standard' },
  pc_best: { vi: 'Tốt nhất', en: 'Best' },
  pc_saved_note_pre: { vi: 'Lưu vào mục', en: 'Saved to' },
  pc_saved_note_post: { vi: ', sẵn sàng để in hoặc tải về.', en: ', ready to print or download.' },
  pc_confirm_clear: { vi: 'Gỡ toàn bộ trang khỏi khu Xử lý? Tệp gốc trong Tệp tin vẫn được giữ nguyên.', en: 'Remove all pages from Process? Your files stay in Files.' },
  pc_pick_title: { vi: 'Thêm trang từ Tệp tin', en: 'Add pages from Files' },
  pc_export_failed: { vi: 'Xuất PDF thất bại', en: 'Export failed' },

  // CardEditor & CropEditor
  ce_title: { vi: 'Ghép 2 mặt thẻ CCCD', en: 'ID card copy' },
  ce_desc: { vi: 'Đặt cả 2 mặt thẻ (CCCD / CMND / GPLX) trên 1 tờ A4 đúng kích thước thật ISO ID-1 (85,6 × 54 mm). Chụp ảnh hoặc chọn từ Tệp tin rồi chỉnh khung cắt nếu cần.', en: 'Both sides of a card (CCCD / ID card) on one A4 sheet at real ISO ID-1 size (85.6 × 54 mm). Take a photo or pick pictures from Files, then adjust the crop if needed.' },
  ce_front: { vi: 'Mặt trước', en: 'Front' },
  ce_back: { vi: 'Mặt sau', en: 'Back' },
  ce_not_set: { vi: 'Chưa chọn ảnh', en: 'Not set yet' },
  ce_processing: { vi: 'Đang xử lý…', en: 'Processing…' },
  ce_photo_upload: { vi: 'Chụp / Tải ảnh', en: 'Photo / Upload' },
  ce_from_files: { vi: 'Từ Tệp tin', en: 'From Files' },
  ce_landscape: { vi: 'Thẻ nằm ngang', en: 'Landscape card' },
  ce_portrait: { vi: 'Thẻ nằm dọc', en: 'Portrait card' },
  ce_adjust_front: { vi: 'Chỉnh khung mặt trước', en: 'Adjust the front' },
  ce_adjust_back: { vi: 'Chỉnh khung mặt sau', en: 'Adjust the back' },
  ce_pick_front: { vi: 'Chọn ảnh mặt trước thẻ', en: 'Choose the front of the card' },
  ce_pick_back: { vi: 'Chọn ảnh mặt sau thẻ', en: 'Choose the back of the card' },
  cr_title: { vi: 'Cắt viền & xoay', en: 'Crop and rotate' },
  cr_auto: { vi: 'Tự nhận diện', en: 'Auto-detect' },
  cr_whole: { vi: 'Cả trang', en: 'Whole page' },
  cr_no_object: { vi: 'Không tự tìm thấy khung tài liệu trên trang', en: 'Could not find an object on the page' },

  // PrintDialog
  pd_title: { vi: 'In {name}', en: 'Print {name}' },
  pd_margin_hint: { vi: 'Đường nét đứt là vùng in được của máy in.', en: 'The dashed line shows what the printer can reach.' },
  pd_preparing: { vi: 'Đang xử lý trang {cur} / {total}', en: 'Preparing page {cur} of {total}' },
  pd_sending: { vi: 'Đang gửi sang máy in', en: 'Sending to the printer' },
  pd_finishing: { vi: 'Đang hoàn tất trang cuối', en: 'Finishing the last page' },
  pd_render_hint: { vi: 'Các trang được xử lý ngay trên trình duyệt rồi gửi sang ESP32-S3.', en: 'Pages are prepared here in the browser, then sent.' },
  pd_send_hint: { vi: 'Máy in vừa nhận vừa in. Bạn có thể ẩn cửa sổ này và xem tiến độ ở mục Máy in.', en: 'The printer prints while it receives. You can close this window; progress shows on the Printer page.' },
  pd_copies: { vi: 'Số bản in', en: 'Copies' },
  pd_pages: { vi: 'Trang in', en: 'Pages' },
  pd_pages_ph: { vi: 'Tất cả {count} trang, hoặc vd: 1-3, 5', en: 'All {count} pages, or e.g. 1-3, 5' },
  pd_pages_err: { vi: 'Nhập từ 1 đến {count}, ví dụ "1-3, 5"', en: 'Pages 1 to {count}, e.g. "1-3, 5"' },
  pd_paper: { vi: 'Khổ giấy', en: 'Paper' },
  pd_size: { vi: 'Tỉ lệ', en: 'Size' },
  pd_fit: { vi: 'Vừa trang', en: 'Fit to page' },
  pd_fill: { vi: 'Phủ đầy trang', en: 'Fill page' },
  pd_actual: { vi: 'Kích thước thật', en: 'Actual size' },
  pd_orient: { vi: 'Hướng giấy', en: 'Orientation' },
  pd_auto: { vi: 'Tự động', en: 'Auto' },
  pd_portrait: { vi: 'Dọc', en: 'Portrait' },
  pd_landscape: { vi: 'Ngang', en: 'Landscape' },
  pd_color: { vi: 'Màu sắc', en: 'Color' },
  pd_color_opt: { vi: 'Màu', en: 'Color' },
  pd_bw_opt: { vi: 'Đen trắng', en: 'Black & white' },
  pd_quality: { vi: 'Độ phân giải', en: 'Quality' },
  pd_dpi600: { vi: 'Nét · 600 dpi', en: 'Standard · 600 dpi' },
  pd_dpi300: { vi: 'Nhanh · 300 dpi', en: 'Fast · 300 dpi' },
  pd_dpi_hint: { vi: '300 dpi chỉ gửi 1/4 dung lượng: in ảnh nhanh hơn nhiều.', en: '300 dpi sends a quarter of the data: quicker for photos.' },
  pd_hide: { vi: 'Ẩn', en: 'Hide' },
  pd_blocker_offline: { vi: 'Không kết nối được với ESP32-S3.', en: 'The printer box is not reachable.' },
  pd_blocker_nousb: { vi: 'Chưa cắm máy in vào cổng USB OTG của ESP32-S3.', en: 'No printer is connected to the printer box.' },
  pd_blocker_busy: { vi: 'Máy in đang bận xử lý lệnh in khác.', en: 'The printer is busy with another job.' },
  pd_printed: { vi: 'Đã gửi in {n} trang của {name}', en: 'Printed {n} page(s) of {name}' },
  pd_canceled: { vi: 'Đã hủy in', en: 'Print canceled' },
  pd_failed: { vi: 'In thất bại', en: 'Print failed' },

  // FilePicker & Viewer
  fp_empty: { vi: 'Chưa có tệp nào: hãy tải lên một tệp.', en: 'No files yet: upload one.' },
  fp_add: { vi: 'Thêm', en: 'Add' },

  // SettingsView
  st_wifi_title: { vi: 'Wi-Fi & AirPrint', en: 'Wi-Fi & AirPrint' },
  st_scan_wifi: { vi: 'Quét Wi-Fi', en: 'Scan Wi-Fi' },
  st_found_wifi: { vi: 'Tìm thấy {n} mạng Wi-Fi', en: 'Found {n} Wi-Fi network(s)' },
  st_scan_fail: { vi: 'Quét Wi-Fi thất bại', en: 'Scan failed' },
  st_ap_banner: { vi: 'Đang phát Wi-Fi cài đặt (HP-AirPrint-Setup · {ip}). Chọn mạng Wi-Fi 2,4 GHz bên dưới rồi bấm Lưu.', en: 'Setup AP mode active (HP-AirPrint-Setup · {ip}). Pick your 2.4 GHz Wi-Fi below and save.' },
  st_sta_info: { vi: 'Đang kết nối {ssid} · IP {ip} ({rssi} dBm) · Địa chỉ AirPrint:', en: 'Connected to {ssid} · IP {ip} ({rssi} dBm) · AirPrint URI:' },
  st_open_net: { vi: 'Không mật khẩu', en: 'Open' },
  st_ssid_label: { vi: 'Tên Wi-Fi (2,4 GHz)', en: 'Wi-Fi SSID (2.4 GHz)' },
  st_ssid_ph: { vi: 'Nhập tên mạng Wi-Fi nhà bạn', en: 'Your router Wi-Fi name' },
  st_pass_label: { vi: 'Mật khẩu Wi-Fi', en: 'Wi-Fi Password' },
  st_pass_ph: { vi: 'Để trống nếu giữ nguyên mật khẩu cũ (hoặc Wi-Fi mở)', en: 'Leave blank to keep existing password (or for open Wi-Fi)' },
  st_name_label: { vi: 'Tên máy in AirPrint', en: 'AirPrint Printer Name' },
  st_host_label: { vi: 'Tên miền nội bộ (.local)', en: 'Hostname (.local)' },
  st_save_reboot: { vi: 'Lưu & Khởi động lại', en: 'Save & Reboot' },
  st_boot_hint: { vi: 'Nhấn giữ nút BOOT (GPIO 0) 5 giây để xóa Wi-Fi về chế độ AP.', en: 'Hold BOOT button (GPIO 0) 5s to reset Wi-Fi back to AP setup.' },
  st_enter_ssid: { vi: 'Vui lòng nhập tên mạng Wi-Fi', en: 'Enter a Wi-Fi SSID' },
  st_saved_rebooting: { vi: 'Đã lưu! ESP32-S3 sẽ khởi động lại sau 2 giây và kết nối Wi-Fi mới.', en: 'Saved! ESP32-S3 is rebooting to connect to the new Wi-Fi…' },
  st_save_err: { vi: 'Lỗi lưu cấu hình', en: 'Save error' },

  // Settings: Language, Theme & PWA
  st_lang_title: { vi: 'Ngôn ngữ giao diện', en: 'Interface Language' },
  st_lang_hint: { vi: 'Chuyển đổi ngay lập tức giữa Tiếng Việt (đầy đủ dấu) và English.', en: 'Switch instantly between Vietnamese and English.' },
  st_theme_title: { vi: 'Giao diện Sáng / Tối', en: 'Appearance (Theme)' },
  st_theme_hint: { vi: 'Chọn Sáng, Tối hoặc Tự động theo cài đặt của điện thoại / máy tính.', en: 'Choose Light, Dark, or follow your device system theme automatically.' },
  theme_auto: { vi: 'Tự động', en: 'Auto' },
  theme_light: { vi: 'Sáng', en: 'Light' },
  theme_dark: { vi: 'Tối', en: 'Dark' },
  theme_switch_tip: { vi: 'Đổi giao diện ({mode})', en: 'Switch theme ({mode})' },
  pwa_title: { vi: 'Cài thành ứng dụng trên điện thoại (PWA)', en: 'Install as Mobile App (PWA)' },
  pwa_hint: { vi: 'iPhone (Safari): bấm Chia sẻ → Thêm vào MH chính. Android (Chrome): bấm Menu ⋮ → Thêm vào màn hình chính để mở toàn màn hình như ứng dụng in riêng.', en: 'iPhone (Safari): tap Share → Add to Home Screen. Android (Chrome): tap Menu ⋮ → Add to Home screen to launch fullscreen like a native printer app.' },
  pwa_installed: { vi: 'Đang chạy ở chế độ ứng dụng toàn màn hình (PWA).', en: 'Running in fullscreen app mode (PWA).' },
  pwa_install_btn: { vi: 'Cài đặt ứng dụng', en: 'Install App' },

  // Settings: Diagnostics
  st_diag_title: { vi: 'Chẩn đoán USB & AirPrint', en: 'USB & AirPrint Diagnostics' },
  st_usb_dev: { vi: 'Thiết bị USB', en: 'USB Device' },
  st_serial: { vi: 'Số sê-ri', en: 'Serial' },
  st_usb_ch: { vi: 'Kênh USB', en: 'USB Channel' },
  st_channel_unit: { vi: 'kênh', en: 'channel(s)' },
  st_traffic: { vi: 'Lưu lượng in', en: 'Print traffic' },
  st_traffic_fmt: { vi: '{jobs} lệnh in · {bytes} · {req} yêu cầu IPP ({err} lỗi)', en: '{jobs} print jobs · {bytes} · {req} IPP req ({err} err)' },
  st_sys: { vi: 'Hệ thống ESP32-S3', en: 'ESP32-S3 System' },
  st_sys_fmt: { vi: 'SRAM trống {ram} KB (min {min} KB) · Reset: {rst} · {m}p {s}s', en: 'Free SRAM {ram} KB (min {min} KB) · Reset: {rst} · {m}m {s}s' },
  st_psram: { vi: 'Bộ nhớ PSRAM', en: 'PSRAM Memory' },
  st_psram_fmt: { vi: 'Đang dùng {used} / {total} (trống {free})', en: 'Using {used} / {total} ({free} free)' },
  st_psram_none: { vi: 'Không có / Chưa bật', en: 'Not available / Disabled' },
  st_dry_run_on: { vi: 'In thử (Dry-run): ĐANG BẬT', en: 'Dry-run: ON' },
  st_dry_run_off: { vi: 'In thử (Dry-run): Tắt', en: 'Dry-run: Off' },
  st_dry_run_enabled: { vi: 'Đã bật chế độ In thử (nhận lệnh iPhone/Android nhưng không tốn giấy/mực)', en: 'Dry-run enabled (accepts jobs without printing)' },
  st_dry_run_disabled: { vi: 'Đã tắt chế độ In thử — in ra máy in HP bình thường', en: 'Dry-run disabled — printing normally' },
  st_loading: { vi: 'Đang tải thông tin thiết bị…', en: 'Loading device info…' },
  st_reprobe: { vi: 'Đọc lại USB', en: 'Re-probe USB' },
  st_reprobe_ok: { vi: 'Đã đọc lại thông tin máy in USB & làm mới AirPrint!', en: 'USB printer probed and AirPrint refreshed!' },
  st_reprobe_fail: { vi: 'Không đọc được máy in USB (kiểm tra cáp USB OTG).', en: 'Could not probe USB printer (check USB OTG cable).' },
  st_usb_reset: { vi: 'Reset mềm máy in (USB + PJL)', en: 'Soft Reset Printer (USB + PJL)' },
  st_usb_resetting: { vi: 'Đang gửi lệnh reset mềm…', en: 'Sending soft reset…' },
  st_usb_reset_ok: { vi: 'Đã gửi Reset mềm (USB SOFT_RESET + PJL EOJ/RESET) — Máy in đã sẵn sàng!', en: 'Soft reset complete (USB SOFT_RESET + PJL EOJ/RESET) — Printer is Ready!' },
  st_usb_reset_still_err: { vi: 'Đã gửi Reset mềm (USB + PJL), nhưng máy in vẫn báo lỗi phần cứng — hãy kiểm tra giấy, nắp máy hoặc nhấn nút trên máy in.', en: 'Soft reset sent (USB + PJL), but printer still reports a hardware error — check paper, cover, or press the printer button.' },
  st_usb_reset_fail: { vi: 'Không gửi được Reset mềm (chưa cắm máy in vào cổng USB OTG).', en: 'Soft reset failed (printer not connected to USB OTG).' },
  pr_soft_reset_hint: { vi: 'Gửi USB SOFT_RESET + @PJL EOJ + @PJL RESET để xóa treo lệnh/kẹt bộ đệm USB (không xóa được lỗi kẹt giấy hoặc mở nắp vật lý).', en: 'Sends USB SOFT_RESET + @PJL EOJ + @PJL RESET to clear stuck jobs or USB buffers (physical paper jams or open cover still require checking the printer).' },
  st_reboot: { vi: 'Khởi động lại ESP32', en: 'Reboot ESP32' },
  st_rebooting: { vi: 'Đang khởi động lại ESP32-S3…', en: 'Rebooting ESP32-S3…' },

  // Settings: Web OTA Firmware Update
  ota_title: { vi: 'Cập nhật Firmware qua mạng (OTA)', en: 'Firmware Update (Web OTA)' },
  ota_desc: { vi: 'Nạp trực tiếp tệp firmware biên dịch (.ino.bin) từ trình duyệt — giữ nguyên cài đặt Wi-Fi, tên máy in, đèn RGB và mốc mực.', en: 'Flash a compiled firmware binary (.ino.bin) directly from your browser — keeps your Wi-Fi, printer name, RGB LED, and toner calibration.' },
  ota_current: { vi: 'Phiên bản hiện tại', en: 'Current firmware' },
  ota_partition: { vi: 'Phân vùng đang chạy', en: 'Active slot' },
  ota_max_size: { vi: 'Dung lượng OTA tối đa', en: 'Max OTA size' },
  ota_pick_file: { vi: 'Chọn tệp .bin', en: 'Choose .bin file' },
  ota_no_file: { vi: 'Chưa chọn tệp firmware nào (ví dụ: hp_airprint_s3.ino.bin)', en: 'No firmware file selected (e.g. hp_airprint_s3.ino.bin)' },
  ota_flash_btn: { vi: 'Tải lên & Cập nhật', en: 'Upload & Update' },
  ota_hint: { vi: 'Chỉ chọn tệp ứng dụng hp_airprint_s3.ino.bin (không dùng merged.bin). Không rút nguồn ESP32-S3 trong lúc nạp.', en: 'Upload the application binary hp_airprint_s3.ino.bin only (not merged.bin). Do not unplug ESP32-S3 while updating.' },
  ota_warn_merged: { vi: 'Cảnh báo: Tên tệp có chứa "merged" hoặc "bootloader" — hãy chọn tệp ứng dụng hp_airprint_s3.ino.bin!', en: 'Warning: Filename looks like a merged/bootloader image — pick hp_airprint_s3.ino.bin instead!' },
  ota_err_ext: { vi: 'Vui lòng chọn tệp firmware có đuôi .bin', en: 'Please select a .bin firmware file' },
  ota_err_size: { vi: 'Tệp quá lớn ({size}) so với phân vùng OTA ({max})', en: 'File is too large ({size}) for the OTA partition ({max})' },
  ota_err_busy: { vi: 'Đang có lệnh in chạy — vui lòng chờ in xong trước khi cập nhật OTA.', en: 'A print job is active — wait until printing finishes before starting OTA.' },
  ota_confirm: { vi: 'Cập nhật firmware ESP32-S3 bằng tệp "{name}" ({size})? Thiết bị sẽ tự khởi động lại sau khi nạp xong.', en: 'Flash ESP32-S3 with "{name}" ({size})? The device will reboot automatically when finished.' },
  ota_uploading: { vi: 'Đang tải lên & ghi Flash… {pct}%', en: 'Uploading & flashing… {pct}%' },
  ota_verifying: { vi: 'Đang xác thực gói firmware…', en: 'Verifying firmware image…' },
  ota_rebooting: { vi: 'Cập nhật thành công! ESP32-S3 đang khởi động lại — trang sẽ tự tải lại khi kết nối lại…', en: 'Update succeeded! ESP32-S3 is rebooting — this page will reload automatically once online…' },
  ota_done_reload: { vi: 'ESP32-S3 đã trực tuyến trở lại! Đang tải lại giao diện…', en: 'ESP32-S3 is back online! Reloading…' },
  ota_failed: { vi: 'Cập nhật OTA thất bại', en: 'OTA update failed' },
  ota_net_err: { vi: 'Mất kết nối mạng trong lúc tải firmware lên', en: 'Network connection interrupted during upload' },
  ota_gh_title: { vi: 'Cập nhật trực tuyến từ GitHub Releases', en: 'Online Update from GitHub Releases' },
  ota_gh_check: { vi: 'Kiểm tra bản mới', en: 'Check for updates' },
  ota_gh_checking: { vi: 'Đang kiểm tra…', en: 'Checking…' },
  ota_gh_new_badge: { vi: 'Mới', en: 'New' },
  ota_gh_avail: { vi: 'Có bản mới: {tag}', en: 'Update available: {tag}' },
  ota_gh_uptodate: { vi: 'Đang dùng bản mới nhất ({tag})', en: 'Up to date ({tag})' },
  ota_gh_update_btn: { vi: 'Cập nhật ngay (1 chạm)', en: 'Update Now (1-Click)' },
  ota_gh_reinstall_btn: { vi: 'Cập nhật lại bản này (1 chạm)', en: 'Reinstall from GitHub (1-Click)' },
  ota_gh_download_btn: { vi: 'Tải tệp .bin', en: 'Download .bin' },
  ota_gh_view_notes: { vi: 'Xem trên GitHub', en: 'View on GitHub' },
  ota_gh_confirm: { vi: 'Cho ESP32-S3 tự tải và nạp bản {tag} ({size}) trực tiếp từ GitHub Releases? Thiết bị sẽ tự khởi động lại sau khi nạp xong.', en: 'Download and flash {tag} ({size}) directly from GitHub Releases onto ESP32-S3? The device will reboot automatically when finished.' },
  ota_gh_connecting: { vi: 'ESP32-S3 đang kết nối GitHub Releases…', en: 'ESP32-S3 is connecting to GitHub Releases…' },
  ota_gh_downloading: { vi: 'ESP32-S3 đang tải & ghi Flash từ GitHub… {pct}%', en: 'ESP32-S3 downloading & flashing from GitHub… {pct}%' },
  ota_gh_check_err: { vi: 'Không thể kiểm tra GitHub (kiểm tra kết nối Internet)', en: 'Could not reach GitHub (check Internet connection)' },
  ota_gh_ap_note: { vi: 'Kết nối ESP32-S3 vào Wi-Fi có Internet để dùng cập nhật 1 chạm từ GitHub.', en: 'Connect ESP32-S3 to a Wi-Fi network with Internet to use 1-click GitHub OTA.' },
  ota_manual_divider: { vi: 'Hoặc nạp thủ công từ tệp .bin trên máy (không cần Internet)', en: 'Or flash manually from a local .bin file (works offline)' },

  // Settings: RGB LED
  rgb_title: { vi: 'Đèn LED RGB trên mạch', en: 'Onboard RGB LED' },
  rgb_flash: { vi: 'Nháy tìm mạch', en: 'Flash Identify' },
  rgb_flashing: { vi: 'Đang nháy trắng đèn LED RGB!', en: 'Flashing RGB LED!' },
  rgb_mode: { vi: 'Chế độ đèn', en: 'LED Mode' },
  rgb_m_status: { vi: 'Theo trạng thái', en: 'Status' },
  rgb_m_solid: { vi: 'Màu tĩnh', en: 'Solid' },
  rgb_m_breathe: { vi: 'Nhịp thở', en: 'Breathe' },
  rgb_m_rainbow: { vi: 'Cầu vồng', en: 'Rainbow' },
  rgb_m_off: { vi: 'Tắt đèn', en: 'Off' },
  rgb_brightness: { vi: 'Độ sáng', en: 'Brightness' },
  rgb_color: { vi: 'Màu tùy chỉnh (Màu tĩnh / Nhịp thở)', en: 'Custom Color (Solid / Breathe)' },
  rgb_pin: { vi: 'Chân LED RGB trên ESP32-S3', en: 'ESP32-S3 RGB Pin' },
  rgb_pin_def: { vi: 'GPIO 48 (Mặc định)', en: 'GPIO 48 (Default)' },
  rgb_pin_v11: { vi: 'GPIO 38 (Bản v1.1)', en: 'GPIO 38 (v1.1)' },
  rgb_saved: { vi: 'Đã lưu cấu hình đèn RGB!', en: 'RGB LED settings saved!' },
  rgb_err: { vi: 'Lỗi cập nhật đèn RGB', en: 'RGB error' },
  rgb_status_colors_title: { vi: 'Tùy chỉnh màu cho từng trạng thái & lỗi', en: 'Customize Per-State & Error Colors' },
  rgb_status_colors_hint: { vi: 'Chọn màu bất kỳ sẽ sáng thử trực tiếp trên đèn ESP32 trong 1,6 giây và tự lưu.', en: 'Picking any color previews it live on the ESP32 LED for 1.6 s and saves automatically.' },
  rgb_reset_colors: { vi: 'Khôi phục màu mặc định', en: 'Reset default colors' },
  rgb_reset_done: { vi: 'Đã khôi phục toàn bộ màu trạng thái về mặc định!', en: 'Status colors reset to defaults!' },
  rgb_st_ready: { vi: 'Sẵn sàng (Ready)', en: 'Ready' },
  rgb_st_print: { vi: 'Đang in (Nháy nhịp)', en: 'Printing (Pulse)' },
  rgb_st_nousb: { vi: 'Chưa cắm USB (Thở chậm)', en: 'USB Unplugged (Breathe)' },
  rgb_st_ap: { vi: 'Phát Wi-Fi AP (Thở chậm)', en: 'AP Setup (Breathe)' },
  rgb_st_wifi: { vi: 'Đang bắt Wi-Fi (Nháy)', en: 'Wi-Fi Connecting (Blink)' },
  rgb_st_error: { vi: 'Hết giấy / Lỗi (Nháy nhanh)', en: 'Out of Paper / Error (Blink)' },

  // Settings: Logs
  st_logs_title: { vi: 'Nhật ký trực tiếp', en: 'Live Logs' },
  st_auto_refresh: { vi: 'Tự làm mới', en: 'Auto-refresh' },
  st_refresh: { vi: 'Làm mới', en: 'Refresh' },
  st_clear: { vi: 'Xóa', en: 'Clear' },
  st_no_logs: { vi: '(Chưa có nhật ký nào)', en: '(No logs yet)' },

  // Plural helpers
  unit_page: { vi: 'trang', en: 'page' },
  unit_pages: { vi: 'trang', en: 'pages' },
  unit_file: { vi: 'tệp', en: 'file' },
  unit_files: { vi: 'tệp', en: 'files' },
  page_of: { vi: 'Trang {cur} / {total}', en: 'Page {cur} of {total}' },
  page_num: { vi: 'Trang {n}', en: 'Page {n}' },
} as const;

export type I18nKey = keyof typeof DICT;

export function t(key: I18nKey, vars?: Record<string, string | number>): string {
  let s: string = DICT[key][i18n.lang];
  if (vars) {
    for (const [k, v] of Object.entries(vars)) {
      s = s.replaceAll(`{${k}}`, String(v));
    }
  }
  return s;
}

export function pluralPages(n: number): string {
  return `${n} ${n === 1 ? t('unit_page') : t('unit_pages')}`;
}

export function pluralFiles(n: number): string {
  return `${n} ${n === 1 ? t('unit_file') : t('unit_files')}`;
}
