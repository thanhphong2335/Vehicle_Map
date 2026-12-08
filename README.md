# MotoMap S3 — Tài liệu LaTeX (Báo cáo & Slide thuyết trình)

Nhánh **`docs/latex`** chứa mã nguồn LaTeX độc lập cho đồ án môn học **CO3053 — Hệ thống Nhúng (HK261)** của **Nhóm 8 — MotoMap S3**, tách biệt khỏi mã nguồn firmware ở nhánh `main` để cả nhóm tiện cộng tác chỉnh sửa trên **Overleaf** hoặc biên dịch cục bộ.

## Cấu trúc thư mục

```text
.
├── final_report/          # Dự án LaTeX Báo cáo kỹ thuật tổng kết (Final Report)
│   ├── main.tex           # Tệp chính để biên dịch (Main document)
│   ├── content/           # Trang bìa, Thông tin chung & phân công, Mục 1–7
│   └── picture/           # Logo BK & ảnh chụp demo thực địa (DEMO_2)
└── presentation/          # Dự án LaTeX Beamer Slide thuyết trình
    ├── main.tex           # Tệp chính để biên dịch (Aspect ratio 16:9)
    ├── Sections/          # 4 phần thuyết trình (Tổng quan, Kiến trúc, Tính năng, Demo)
    └── images/            # Khung nền vector & ảnh thực nghiệm
```

## Hướng dẫn chỉnh sửa & biên dịch

### Cách 1: Dùng Overleaf (Khuyên dùng khi làm việc nhóm)
1. Nén hoặc import từng thư mục (`final_report/` hoặc `presentation/`) lên Overleaf (hoặc đồng bộ trực tiếp qua GitHub Integration tới nhánh `docs/latex`).
2. Vào **Menu -> Compiler** và chọn **`pdfLaTeX`** (bắt buộc để hỗ trợ gói tiếng Việt `vietnam` / `T5 fontenc`).
3. Đặt **Main document** là `main.tex` rồi nhấn **Recompile**.

### Cách 2: Biên dịch cục bộ (MiKTeX / TeX Live)
Chạy tối thiểu 2 lượt `pdflatex` để cập nhật Mục lục và tham chiếu chéo:

```powershell
# Biên dịch Final Report
cd final_report
pdflatex -interaction=nonstopmode main.tex
pdflatex -interaction=nonstopmode main.tex

# Biên dịch Slide thuyết trình
cd ..\presentation
pdflatex -interaction=nonstopmode main.tex
pdflatex -interaction=nonstopmode main.tex
```
