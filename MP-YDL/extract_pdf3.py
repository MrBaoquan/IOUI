import fitz  # pymupdf

doc = fitz.open(r'O:\DevModules\IODevice\IOUI\MP-YDL\影动力播控平台标准协议V1.0.09.pdf')
print('Pages:', len(doc))
for i in range(len(doc)):
    page = doc[i]
    text = page.get_text()
    if text.strip():
        print(f'--- Page {i+1} ---')
        print(text)
    else:
        print(f'--- Page {i+1} (no text) ---')
