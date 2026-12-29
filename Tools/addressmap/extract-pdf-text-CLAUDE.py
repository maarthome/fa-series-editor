import sys, pdfplumber
src = sys.argv[1]; out = sys.argv[2]
with pdfplumber.open(src) as pdf:
    with open(out, 'w', encoding='utf-8') as f:
        for i, page in enumerate(pdf.pages, 1):
            f.write("\n===== PAGE %d =====\n" % i)
            f.write(page.extract_text(x_tolerance=1.5, layout=False) or "")
print("done")
