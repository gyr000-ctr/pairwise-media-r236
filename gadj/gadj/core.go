package gadj

// MaxCount 是单条记录允许的最大元素数。
const MaxCount = 256

// ErrCode 是错误编号。
type ErrCode int

// 错误编号表。
const (
	ErrTooLong  ErrCode = 1
	ErrChecksum ErrCode = 2
	ErrVersion  ErrCode = 3
	ErrTrunc    ErrCode = 4
)

// 解析状态机的四个阶段。
const (
	stVersion  byte = iota // 等待记录版本字节
	stCount                // 拼装记录头中的大端元素数字段
	stBody                 // 读取小端 4 字节元素载荷
	stChecksum             // 读取 v3 记录末尾的 1 字节校验和
)

// Parser 逐字节增量解析记录流。
//
// 解析器不缓存任何输入字节：跨 Feed 存活的状态全部是定长标量，因此无论
// 调用方按什么粒度切分字节，一条记录的相邻差之和都只在整条记录收齐后
// 结算一次，落在分片接缝处的相邻对不会被丢掉，任意切法都与整条重算一致。
// 每个 Parser 实例各自持有错误序列，三种版本的记录混排也不会串状态；
// 常驻工作内存与流的总长度无关（结构体本身只有几十字节）。
type Parser struct {
	state  byte
	closed bool

	ver     byte   // 当前记录版本号（1/2/3）
	w       uint8  // 元素数字段宽度：v1=1，v2=2，v3=4
	hdrLeft uint8  // 元素数字段尚未读入的字节数
	cnt     uint32 // 当前记录声明的元素数

	bodyLeft int    // 载荷尚未读入的字节数
	valPos   uint8  // 当前元素已组包的字节数（0..3）
	val      uint32 // 正在组包的小端元素

	sum      byte    // v3 载荷字节累加和（按 byte 自然模 256）
	havePrev bool    // 当前记录是否已读入第一个元素
	prev     int32   // 上一个元素按 int32 解释的值
	adj      float64 // 当前记录的相邻差之和

	errs []ErrCode
}

func width(ver byte) (int, bool) {
	switch ver {
	case 1:
		return 1, true
	case 2:
		return 2, true
	case 3:
		return 4, true
	}
	return 0, false
}

// New 构造解析器。
func New() *Parser {
	return &Parser{}
}

// Feed 喂入一段字节，返回本次调用内完整解出的各条记录结果（每条记录一个
// 相邻差之和）。畸形记录只登记错误编号、不产出结果，解析随即继续，因此
// 本方法不会 panic，第二个返回值始终为 nil。
func (p *Parser) Feed(chunk []byte) ([]float64, error) {
	var out []float64
	for _, b := range chunk {
		switch p.state {
		case stVersion:
			w, ok := width(b)
			if !ok {
				// 不支持的版本：无法推断记录边界，只丢弃这一个字节，
				// 下一个字节起重新按版本号同步，后续记录照常解析。
				p.errs = append(p.errs, ErrVersion)
				continue
			}
			p.ver = b
			p.w = uint8(w)
			p.hdrLeft = uint8(w)
			p.cnt = 0
			p.state = stCount

		case stCount:
			// 元素数字段为大端序。
			p.cnt = p.cnt<<8 | uint32(b)
			p.hdrLeft--
			if p.hdrLeft != 0 {
				continue
			}
			if p.cnt > MaxCount {
				// 长度越界在头部即可判定：不按声明长度分配或跳段，
				// 登记 ErrTooLong 后回到等待版本字节的状态重新同步。
				p.errs = append(p.errs, ErrTooLong)
				p.state = stVersion
				continue
			}
			p.bodyLeft = int(p.cnt) * 4
			p.sum = 0
			p.val = 0
			p.valPos = 0
			p.havePrev = false
			p.prev = 0
			p.adj = 0
			if p.bodyLeft == 0 {
				// 空载荷记录：v3 仍有一个校验字节，其余版本直接结算。
				if p.ver == 3 {
					p.state = stChecksum
				} else {
					out = append(out, 0)
					p.state = stVersion
				}
			} else {
				p.state = stBody
			}

		case stBody:
			// 元素为小端 4 字节，逐字节组包；校验和同时累加载荷字节。
			p.val |= uint32(b) << (8 * p.valPos)
			p.sum += b
			p.valPos++
			p.bodyLeft--
			if p.valPos == 4 {
				v := int32(p.val)
				if p.havePrev {
					// 相邻差按 int32 减法解释后取绝对值，与协议参考
					// 统计口径一致；累加顺序与逐条重算相同。
					d := v - p.prev
					if d < 0 {
						d = -d
					}
					p.adj += float64(d)
				} else {
					p.havePrev = true
				}
				p.prev = v
				p.val = 0
				p.valPos = 0
			}
			if p.bodyLeft == 0 {
				if p.ver == 3 {
					p.state = stChecksum
				} else {
					out = append(out, p.adj)
					p.state = stVersion
				}
			}

		case stChecksum:
			if b != p.sum {
				// 校验不符：整条记录作废，不产出结果；校验字节已消费，
				// 帧边界仍然对齐，直接继续下一条记录。
				p.errs = append(p.errs, ErrChecksum)
			} else {
				out = append(out, p.adj)
			}
			p.state = stVersion
		}
	}
	return out, nil
}

// Close 结束解析。若仍有记录只解析了一半（版本/计数/载荷/校验任一中途
// 结束），追加一次 ErrTrunc 编号。重复调用安全，不会重复上报。
func (p *Parser) Close() error {
	if p.closed {
		return nil
	}
	p.closed = true
	if p.state != stVersion {
		p.errs = append(p.errs, ErrTrunc)
	}
	return nil
}

// Errors 返回截至目前的错误编号序列（含历次 Feed 与 Close 上报的全部错误）。
func (p *Parser) Errors() []ErrCode {
	return p.errs
}
