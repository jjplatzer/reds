package main

import (
	"fmt"
	"go/ast"
	"go/parser"
	"go/token"
	"reflect"
	"strconv"
)

type monoGlyph struct {
	Name   string
	StepX  int
	Bounds [2]int
	Offset [2]int
	Bitmap []uint32
}

type monoFont struct {
	PointSize int
	Width     int
	Height    int
	Glyphs    []monoGlyph
}

type cursorBitmap struct {
	Name    string
	Width   int
	Height  int
	Hotspot [2]int
	Pixels  []uint32
}

// Decode only static Go literals. Importing stars/assets would also build
// REDS' renderer and its OpenGL dependencies. No source code is executed here.
type literals struct {
	path string
	vars map[string]ast.Expr
}

func readLiterals(path string) (*literals, error) {
	f, err := parser.ParseFile(token.NewFileSet(), path, nil, 0)
	if err != nil {
		return nil, err
	}
	l := &literals{path: path, vars: make(map[string]ast.Expr)}
	for _, decl := range f.Decls {
		g, ok := decl.(*ast.GenDecl)
		if !ok || (g.Tok != token.VAR && g.Tok != token.CONST) {
			continue
		}
		for _, spec := range g.Specs {
			v := spec.(*ast.ValueSpec)
			if len(v.Names) != len(v.Values) {
				continue
			}
			for i, name := range v.Names {
				if _, exists := l.vars[name.Name]; exists {
					return nil, fmt.Errorf("%s: duplicate declaration %s", path, name.Name)
				}
				l.vars[name.Name] = v.Values[i]
			}
		}
	}
	return l, nil
}

func (l *literals) decode(name string, dst any) error {
	expr, ok := l.vars[name]
	if !ok {
		return fmt.Errorf("%s: missing declaration %s", l.path, name)
	}
	if err := l.value(expr, reflect.ValueOf(dst).Elem(), 0); err != nil {
		return fmt.Errorf("%s: %s: %w", l.path, name, err)
	}
	return nil
}

// This deliberately rejects expressions outside the generated data's literal
// subset rather than guessing their values. Bounds also prevent bad sparse
// indexes or recursive aliases from allocating unbounded memory.
func (l *literals) value(expr ast.Expr, dst reflect.Value, depth int) error {
	if depth > 32 {
		return fmt.Errorf("literal nesting/alias depth exceeds 32")
	}
	if id, ok := expr.(*ast.Ident); ok {
		if id.Name == "nil" && (dst.Kind() == reflect.Pointer || dst.Kind() == reflect.Slice || dst.Kind() == reflect.Map) {
			return nil
		}
		e, exists := l.vars[id.Name]
		if !exists {
			return fmt.Errorf("unknown literal reference %s", id.Name)
		}
		return l.value(e, dst, depth+1)
	}
	if dst.Kind() == reflect.Pointer {
		if u, ok := expr.(*ast.UnaryExpr); ok && u.Op == token.AND {
			expr = u.X
		}
		dst.Set(reflect.New(dst.Type().Elem()))
		return l.value(expr, dst.Elem(), depth+1)
	}
	if dst.Kind() == reflect.Int || dst.Kind() == reflect.Uint32 {
		negative := false
		if u, ok := expr.(*ast.UnaryExpr); ok && (u.Op == token.SUB || u.Op == token.ADD) {
			negative = u.Op == token.SUB
			expr = u.X
		}
		n, ok := expr.(*ast.BasicLit)
		if !ok || n.Kind != token.INT {
			return fmt.Errorf("expected integer literal, got %T", expr)
		}
		s := n.Value
		if negative {
			s = "-" + s
		}
		v, err := strconv.ParseInt(s, 0, 64)
		if err != nil {
			return err
		}
		if dst.Kind() == reflect.Uint32 {
			if v < 0 || v > 0xffffffff {
				return fmt.Errorf("integer %s is outside uint32", s)
			}
			dst.SetUint(uint64(v))
		} else {
			if dst.OverflowInt(v) {
				return fmt.Errorf("integer %s overflows int", s)
			}
			dst.SetInt(v)
		}
		return nil
	}
	if dst.Kind() == reflect.String {
		s, ok := expr.(*ast.BasicLit)
		if !ok || s.Kind != token.STRING {
			return fmt.Errorf("expected string literal, got %T", expr)
		}
		v, err := strconv.Unquote(s.Value)
		if err != nil {
			return err
		}
		dst.SetString(v)
		return nil
	}
	c, ok := expr.(*ast.CompositeLit)
	if !ok {
		return fmt.Errorf("expected composite literal for %s, got %T", dst.Type(), expr)
	}
	switch dst.Kind() {
	case reflect.Struct:
		seen := make(map[string]bool)
		for _, e := range c.Elts {
			kv, ok := e.(*ast.KeyValueExpr)
			if !ok {
				return fmt.Errorf("expected named struct fields")
			}
			key, ok := kv.Key.(*ast.Ident)
			if !ok {
				return fmt.Errorf("invalid struct field")
			}
			field := dst.FieldByName(key.Name)
			if !field.IsValid() || seen[key.Name] {
				return fmt.Errorf("unknown or duplicate field %s", key.Name)
			}
			seen[key.Name] = true
			if err := l.value(kv.Value, field, depth+1); err != nil {
				return fmt.Errorf("%s: %w", key.Name, err)
			}
		}
	case reflect.Map:
		dst.Set(reflect.MakeMap(dst.Type()))
		for _, e := range c.Elts {
			kv, ok := e.(*ast.KeyValueExpr)
			if !ok {
				return fmt.Errorf("expected map key/value")
			}
			key, val := reflect.New(dst.Type().Key()).Elem(), reflect.New(dst.Type().Elem()).Elem()
			if err := l.value(kv.Key, key, depth+1); err != nil {
				return err
			}
			if dst.MapIndex(key).IsValid() {
				return fmt.Errorf("duplicate map key %v", key)
			}
			if err := l.value(kv.Value, val, depth+1); err != nil {
				return fmt.Errorf("%v: %w", key, err)
			}
			dst.SetMapIndex(key, val)
		}
	case reflect.Array, reflect.Slice:
		values := make(map[int]ast.Expr)
		index, length := 0, 0
		for _, e := range c.Elts {
			if kv, ok := e.(*ast.KeyValueExpr); ok {
				if err := l.value(kv.Key, reflect.ValueOf(&index).Elem(), depth+1); err != nil {
					return err
				}
				e = kv.Value
			}
			if index < 0 || index >= 65536 || (dst.Kind() == reflect.Array && index >= dst.Len()) {
				return fmt.Errorf("array index %d out of bounds", index)
			}
			if _, exists := values[index]; exists {
				return fmt.Errorf("duplicate array index %d", index)
			}
			values[index] = e
			index++
			length = max(length, index)
		}
		if dst.Kind() == reflect.Slice {
			dst.Set(reflect.MakeSlice(dst.Type(), length, length))
		}
		for i := 0; i < length; i++ {
			if e, exists := values[i]; exists {
				if err := l.value(e, dst.Index(i), depth+1); err != nil {
					return fmt.Errorf("index %d: %w", i, err)
				}
			}
		}
	default:
		return fmt.Errorf("unsupported literal type %s", dst.Type())
	}
	return nil
}
