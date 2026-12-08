import math, random
K='#141414'; W='#ffffff'; Y='#f2c230'; R='#d8452f'; B='#2f5fd0'; G='#2f8f5b'
CREAM='#f6f0e4'; NAVY='#18214a'; SKY='#8fc1ee'; DG='#1d5c3c'; LB='#5b8be0'; OR='#ee8a3a'; PINK='#f3b7a6'
def svg(body, defs=''):
    return f'<svg xmlns="http://www.w3.org/2000/svg" width="1600" height="1200" viewBox="0 0 1600 1200"><defs>{defs}</defs>{body}</svg>'
out={}

# 1 halftone sunset
b=f'<rect width="1600" height="1200" fill="{Y}"/>'
cx,cy=800,560; step=58
for j in range(-2,26):
    for i in range(-2,32):
        x=i*step+(step/2 if j%2 else 0); y=j*step*0.866
        r=min(27.0, max(0,1-math.hypot(x-cx,y-cy)/640)**0.75*34)
        if r>3: b+=f'<circle cx="{x:.1f}" cy="{y:.1f}" r="{r:.1f}" fill="{R}"/>'
b+=f'<path d="M0 900 Q300 740 660 880 T1250 830 T1600 860 L1600 1200 L0 1200Z" fill="{B}"/>'
b+=f'<path d="M0 1020 Q400 900 820 1020 T1600 990 L1600 1200 L0 1200Z" fill="{K}"/>'
out['sunset']=svg(b)

# 2 mountains and lake
b=f'<rect width="1600" height="1200" fill="{SKY}"/>'
b+=f'<circle cx="1180" cy="300" r="130" fill="{W}"/>'
b+=f'<path d="M0 760 L260 420 L430 600 L640 300 L900 640 L1080 470 L1320 700 L1600 520 L1600 800 L0 800Z" fill="{LB}"/>'
b+=f'<path d="M640 300 L720 405 L660 440 L610 400 L560 420Z" fill="{W}"/><path d="M260 420 L315 478 L270 500 L225 468Z" fill="{W}"/><path d="M1080 470 L1140 528 L1090 550 L1040 520Z" fill="{W}"/>'
b+=f'<path d="M0 800 L180 640 L380 760 L620 560 L860 780 L1100 640 L1340 790 L1600 660 L1600 820 L0 820Z" fill="{B}"/>'
b+=f'<path d="M0 820 L220 720 L520 800 L800 730 L1150 810 L1600 740 L1600 840 L0 840Z" fill="{DG}"/>'
b+=f'<rect y="835" width="1600" height="365" fill="{B}"/>'
random.seed(2)
for n in range(26):
    y=870+n*13; wdt=random.randint(120,520); x=random.randint(0,1600-wdt)
    b+=f'<rect x="{x}" y="{y}" width="{wdt}" height="5" rx="2.5" fill="{W}" opacity=".55"/>'
b+=f'<ellipse cx="1180" cy="1010" rx="90" ry="150" fill="{W}" opacity=".35"/>'
for x,h in [(90,150),(170,110),(1450,170),(1380,120),(1520,130)]:
    b+=f'<path d="M{x} 850 L{x-46} 850 L{x} {850-h} L{x+46} 850Z" fill="{K}"/>'
out['mountains']=svg(b)

# 3 sailboat
b=f'<rect width="1600" height="1200" fill="{CREAM}"/>'
b+=f'<circle cx="340" cy="330" r="170" fill="{Y}"/>'
for (x,y,s) in [(980,230,1.0),(1260,360,.7),(620,170,.6)]:
    b+=f'<g transform="translate({x} {y}) scale({s})" fill="{W}" stroke="{SKY}" stroke-width="8"><path d="M-150 40 a60 60 0 0 1 40-100 a85 85 0 0 1 160-20 a65 65 0 0 1 90 120Z"/></g>'
b+=f'<rect y="760" width="1600" height="440" fill="{B}"/>'
for n,(c,o) in enumerate([(LB,0),(B,60),(LB,130),(NAVY,210),(B,300)]):
    y=760+o
    d=f'M0 {y}'
    for k in range(9): d+=f' q100 -36 200 0'
    b+=f'<path d="{d} L1600 1200 L0 1200Z" fill="{c}"/>'
b+=f'<g transform="translate(860 600)"><rect x="-8" y="-380" width="16" height="430" fill="{K}"/><path d="M14 -370 L300 20 L14 20Z" fill="{R}"/><path d="M-14 -300 L-210 20 L-14 20Z" fill="{W}" stroke="{K}" stroke-width="6"/><path d="M-290 50 L330 50 L250 170 L-220 170Z" fill="{K}"/><rect x="-250" y="78" width="530" height="18" fill="{Y}"/></g>'
b+=f'<path d="M0 800 q100 -36 200 0 q100 -36 200 0 q100 -36 200 0 q100 -36 200 0 q100 -36 200 0 q100 -36 200 0 q100 -36 200 0 q100 -36 200 0 L1600 900 L0 900Z" fill="{LB}" opacity=".0"/>'
out['sailboat']=svg(b)

# 4 city at night
b=f'<rect width="1600" height="1200" fill="{NAVY}"/>'
b+=f'<circle cx="1240" cy="280" r="150" fill="{Y}"/><circle cx="1300" cy="240" r="130" fill="{NAVY}"/>'
random.seed(7)
for n in range(70):
    b+=f'<circle cx="{random.randint(0,1600)}" cy="{random.randint(0,620)}" r="{random.choice([3,3,4,6])}" fill="{W}"/>'
x=0
random.seed(11)
back=''
while x<1600:
    wdt=random.randint(90,170); h=random.randint(260,520)
    back+=f'<rect x="{x}" y="{1200-h-120}" width="{wdt}" height="{h+120}" fill="{B}"/>'
    x+=wdt+random.randint(0,30)
b+=back
x=-20
random.seed(5)
while x<1600:
    wdt=random.randint(120,220); h=random.randint(300,700)
    top=1200-h
    b+=f'<rect x="{x}" y="{top}" width="{wdt}" height="{h}" fill="{K}"/>'
    if random.random()<.4: b+=f'<rect x="{x+wdt/2-4}" y="{top-90}" width="8" height="90" fill="{K}"/><circle cx="{x+wdt/2}" cy="{top-94}" r="9" fill="{R}"/>'
    for wy in range(top+34, 1180, 52):
        for wx in range(int(x)+22, int(x+wdt)-30, 44):
            if random.random()<.55: b+=f'<rect x="{wx}" y="{wy}" width="22" height="30" fill="{Y if random.random()<.85 else W}"/>'
    x+=wdt+random.randint(6,26)
out['city']=svg(b)

# 5 tulips
b=f'<rect width="1600" height="1200" fill="{SKY}"/>'
b+=f'<circle cx="1300" cy="230" r="120" fill="{W}"/>'
b+=f'<path d="M0 560 Q400 470 800 540 T1600 500 L1600 1200 L0 1200Z" fill="{G}"/>'
for n,c in enumerate([R,Y,PINK,R,Y]):
    y0=600+n*44
    b+=f'<path d="M0 {y0} Q500 {y0-70+n*8} 1600 {y0-30} L1600 {y0+6} Q500 {y0-34+n*8} 0 {y0+34}Z" fill="{c}"/>'
b+=f'<path d="M0 840 Q500 780 1600 820 L1600 1200 L0 1200Z" fill="{DG}"/>'
random.seed(3)
def tulip(x,y,s,c):
    return (f'<g transform="translate({x} {y}) scale({s})"><path d="M-6 0 Q-14 160 0 330 Q14 160 6 0Z" fill="{K}"/>'
            f'<path d="M0 250 Q-120 200 -150 60 Q-60 120 0 250Z" fill="{G}"/><path d="M0 280 Q120 230 160 100 Q60 150 0 280Z" fill="{G}"/>'
            f'<path d="M-78 -40 Q-90 -190 -40 -150 Q0 -230 40 -150 Q90 -190 78 -40 Q70 50 0 56 Q-70 50 -78 -40Z" fill="{c}"/>'
            f'<path d="M-40 -150 Q-10 -60 0 56 Q10 -60 40 -150 Q0 -210 -40 -150Z" fill="{K}" opacity=".16"/></g>')
for (x,y,s,c) in [(180,820,1.25,R),(470,900,1.0,Y),(760,800,1.4,R),(1060,910,1.05,W),(1330,810,1.3,Y),(1540,920,1.0,R),(320,960,.8,PINK),(920,980,.8,Y),(1200,990,.75,R),(40,980,.8,Y),(620,1000,.7,W)]:
    b+=tulip(x,y,s,c)
out['tulips']=svg(b)

# 6 lighthouse
b=f'<rect width="1600" height="1200" fill="{NAVY}"/>'
b+=f'<path d="M560 318 L1600 60 L1600 420Z" fill="{Y}" opacity=".9"/><path d="M500 318 L0 200 L0 400Z" fill="{Y}" opacity=".5"/>'
random.seed(9)
for n in range(50):
    b+=f'<circle cx="{random.randint(0,1600)}" cy="{random.randint(0,560)}" r="{random.choice([3,3,5])}" fill="{W}"/>'
b+=f'<rect y="820" width="1600" height="380" fill="{B}"/>'
for n in range(7):
    y=850+n*50; d=f'M{-(n%2)*90} {y}'
    for k in range(10): d+=' q90 -30 180 0'
    b+=f'<path d="{d}" fill="none" stroke="{W if n%2 else LB}" stroke-width="8"/>'
b+=f'<path d="M0 1200 L0 760 Q160 660 330 700 Q520 640 700 730 Q860 760 900 900 Q960 1040 1120 1200Z" fill="{K}"/>'
b+=f'<g transform="translate(530 0)"><path d="M-70 700 L-46 370 L46 370 L70 700Z" fill="{W}"/>'
for (y1,y2) in [(430,490),(550,610),(670,700)]:
    wl=lambda y: 46+(y-370)*(24/330)
    b+=f'<path d="M{-wl(y1):.1f} {y1} L{wl(y1):.1f} {y1} L{wl(y2):.1f} {y2} L{-wl(y2):.1f} {y2}Z" fill="{R}"/>'
b+=f'<rect x="-62" y="350" width="124" height="22" fill="{K}"/><rect x="-40" y="280" width="80" height="72" fill="{Y}" stroke="{K}" stroke-width="10"/><path d="M-56 282 L0 220 L56 282Z" fill="{R}"/><rect x="-14" y="640" width="28" height="60" rx="14" fill="{K}"/></g>'
out['lighthouse']=svg(b)

for name,s in out.items(): open(name+'.svg','w').write(s)
