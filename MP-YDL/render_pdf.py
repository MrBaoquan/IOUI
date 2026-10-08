import fitz
import os

doc = fitz.open(r'O:\DevModules\IODevice\IOUI\MP-YDL\影动力播控平台标准协议V1.0.09.pdf')
out_dir = r'O:\DevModules\IODevice\IOUI\MP-YDL\pdf_pages'
os.makedirs(out_dir, exist_ok=True)

for i in range(len(doc)):
    page = doc[i]
    # 2x zoom for better readability
    mat = fitz.Matrix(2, 2)
    pix = page.get_pixmap(matrix=mat)
    out_path = os.path.join(out_dir, f'page_{i+1:02d}.png')
    pix.save(out_path)
    print(f'Saved {out_path} ({pix.width}x{pix.height})')
